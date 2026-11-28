#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <limits.h>

#define MAX_DRIVERS 128
#define MAX_TIME 86400

// Типы команд, ответы и данные о дочерних процессах.
enum { TASK = 1, STATUS, STOP };
typedef struct { int type, seconds; } Command;
typedef struct { int busy, remaining, accepted; } Reply;
typedef struct { pid_t pid; int tx, rx; } Driver;
static Driver drivers[MAX_DRIVERS];
static int count;
static volatile sig_atomic_t stopping;

// Сигнал устанавливает флаг завершения работы.
static void on_signal(int sig) { (void)sig; stopping = 1; }

// Передача всей структуры через канал с учётом частичного чтения и записи.
static int transfer(int fd, void *buf, size_t size, int writing) {
    size_t done = 0;
    while (done < size) {
        ssize_t n = writing ? write(fd, (char *)buf + done, size - done)
                            : read(fd, (char *)buf + done, size - done);
        if (n < 0 && errno == EINTR && !stopping) continue;
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

// Регистрация дескриптора в epoll для ожидания чтения.
static int watch(int ep, int fd) {
    struct epoll_event ev = {.events = EPOLLIN, .data.fd = fd};
    return epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev);
}

// Каждый водитель ожидает команды и истечение собственного таймера.
static void driver_loop(int rx, int tx) {
    // Одноразовый таймер на основе монотонных часов.
    int timer = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    int ep = epoll_create1(EPOLL_CLOEXEC);
    if (timer < 0 || ep < 0 || watch(ep, rx) < 0 || watch(ep, timer) < 0) {
        perror("driver setup"); _exit(1);
    }
    while (!stopping) {
        struct epoll_event events[2];
        int n = epoll_wait(ep, events, 2, -1);
        if (n < 0) { if (errno == EINTR) continue; break; }
        for (int i = 0; i < n; ++i) {
            // Читаем событие истечения таймера.
            if (events[i].data.fd == timer) {
                uint64_t expirations;
                ssize_t bytes = read(timer, &expirations, sizeof expirations);

                if (bytes < 0 && errno != EAGAIN && errno != EINTR) {
                    perror("timer read");
                    goto finish;
            }

            continue;

            }
            Command cmd;
            if (transfer(rx, &cmd, sizeof cmd, 0) < 0 || cmd.type == STOP) goto finish;
            // Определяем оставшееся время заказа с округлением вверх.
            struct itimerspec current;
            if (timerfd_gettime(timer, &current) < 0) goto finish;
            int remaining = (int)current.it_value.tv_sec + (current.it_value.tv_nsec != 0);
            Reply reply = {remaining > 0, remaining, 0};
            // Новый заказ принимается только свободным водителем.
            if (cmd.type == TASK && !reply.busy) {
                struct itimerspec value = {0};
                value.it_value.tv_sec = cmd.seconds;
                if (timerfd_settime(timer, 0, &value, NULL) < 0) goto finish;
                reply = (Reply){1, cmd.seconds, 1};
            }
            if (transfer(tx, &reply, sizeof reply, 1) < 0) goto finish;
        }
    }
finish:
    close(timer); close(ep); close(rx); close(tx); _exit(0);
}

// Создаём два канала: для команд и для ответов водителя.
static void create_driver(void) {
    if (count == MAX_DRIVERS) { puts("Driver limit reached"); return; }
    int a[2], b[2];
    if (pipe(a) < 0) { perror("pipe"); return; }
    if (pipe(b) < 0) { perror("pipe"); close(a[0]); close(a[1]); return; }
    pid_t pid = fork();
    if (pid == 0) {
        // Закрываем унаследованные каналы других водителей.
        for (int i = 0; i < count; ++i) { close(drivers[i].tx); close(drivers[i].rx); }
        close(a[1]); close(b[0]);
        close(STDIN_FILENO);
        driver_loop(a[0], b[1]);
    }
    close(a[0]); close(b[1]);
    if (pid < 0) { perror("fork"); close(a[1]); close(b[0]); return; }
    // Сохраняем PID и рабочие концы каналов в диспетчерской.
    drivers[count++] = (Driver){pid, a[1], b[0]};
    printf("Driver created: PID %ld\n", (long)pid);
}

// Удаляем запись водителя и закрываем его дескрипторы.
static void remove_driver(int i) {
    close(drivers[i].tx); close(drivers[i].rx);
    drivers[i] = drivers[--count];
}

// Проверяем завершение дочерних процессов без блокировки.
static void reap_drivers(void) {
    for (int i = 0; i < count;) {
        pid_t p = waitpid(drivers[i].pid, NULL, WNOHANG);
        if (p == drivers[i].pid || (p < 0 && errno == ECHILD)) remove_driver(i);
        else ++i;
    }
}

// Диспетчер отправляет запрос и ожидает ответ через epoll.
static int request(Driver *d, Command cmd, Reply *reply) {
    if (transfer(d->tx, &cmd, sizeof cmd, 1) < 0) return -1;
    int ep = epoll_create1(EPOLL_CLOEXEC);
    if (ep < 0) return -1;
    if (watch(ep, d->rx) < 0) { close(ep); return -1; }
    struct epoll_event ev;
    int n;
    do { n = epoll_wait(ep, &ev, 1, 2000); } while (n < 0 && errno == EINTR && !stopping);
    close(ep);
    return n > 0 ? transfer(d->rx, reply, sizeof *reply, 0) : -1;
}

static void show_status(Reply r) {
    if (r.busy) printf("Busy %d\n", r.remaining);
    else puts("Available");
}

// Проверяем числовые аргументы команды и допустимый диапазон.
static int number(const char *s, long max, long *out) {
    if (!s || !*s) return 0;
    char *end; errno = 0;
    long n = strtol(s, &end, 10);
    if (errno || *end || n < 1 || n > max) return 0;
    *out = n; return 1;
}

// Завершаем водителя, если обмен данными не удался.
static void failed_driver(int i) {
    puts("Error: driver unavailable");
    kill(drivers[i].pid, SIGTERM);
    while (waitpid(drivers[i].pid, NULL, 0) < 0 && errno == EINTR) {}
    remove_driver(i);
}

// Разбираем команду пользователя и её аргументы.
static void execute(char *line) {
    char *save, *cmd = strtok_r(line, " \t\r\n", &save);
    if (!cmd) return;
    char *a = strtok_r(NULL, " \t\r\n", &save);
    char *b = strtok_r(NULL, " \t\r\n", &save);
    char *extra = strtok_r(NULL, " \t\r\n", &save);
    reap_drivers();
    if (!strcmp(cmd, "exit") && !a) { stopping = 1; return; }
    if (!strcmp(cmd, "create_driver") && !a) { create_driver(); return; }
    if (!strcmp(cmd, "get_drivers") && !a) {
        if (!count) puts("No drivers");
        for (int i = 0; i < count && !stopping;) {
            Reply r;
            printf("PID %ld: ", (long)drivers[i].pid);
            if (request(&drivers[i], (Command){STATUS, 0}, &r) < 0) { failed_driver(i); continue; }
            show_status(r); ++i;
        }
        return;
    }
    int task = !strcmp(cmd, "send_task");
    long pid, seconds = 0;
    if ((!task && strcmp(cmd, "get_status")) || !number(a, INT_MAX, &pid) || extra ||
        (task ? !number(b, MAX_TIME, &seconds) : b != NULL)) {
        puts("Invalid command or arguments"); return;
    }
    // Ищем водителя по PID.
    int i = 0;
    while (i < count && drivers[i].pid != pid) ++i;
    if (i == count) { puts("Driver not found"); return; }
    Reply r;
    if (request(&drivers[i], (Command){task ? TASK : STATUS, (int)seconds}, &r) < 0) {
        failed_driver(i); return;
    }
    if (task && r.accepted) printf("Task accepted: %ld seconds\n", seconds);
    else { if (task) printf("Error: "); show_status(r); }
}

// Настраиваем сигналы и запускаем интерфейс диспетчерской.
int main(void) {
    struct sigaction sa = {.sa_handler = on_signal};
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL); sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);
    puts("Taxi management system");
    puts("create_driver | send_task PID SECONDS | get_status PID | get_drivers | exit");
    char *line = NULL; size_t cap = 0;
    while (!stopping) {
        printf("> "); fflush(stdout);
        if (getline(&line, &cap, stdin) < 0) break;
        execute(line);
    }
    free(line);
    // Завершаем всех водителей и освобождаем ресурсы.
    for (int i = 0; i < count; ++i) {
        Command cmd = {STOP, 0};
        (void)transfer(drivers[i].tx, &cmd, sizeof cmd, 1);
        close(drivers[i].tx); close(drivers[i].rx);
    }
    for (int i = 0; i < count; ++i)
        while (waitpid(drivers[i].pid, NULL, 0) < 0 && errno == EINTR) {}
    puts("All drivers stopped.");
    return 0;
}
