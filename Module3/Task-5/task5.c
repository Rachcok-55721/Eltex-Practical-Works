#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define SHM_NAME "/module3_task5_shm"
#define SEM_NAME "/module3_task5_sem"
#define SHM_BYTES 16384u
#define MAX_VALUES 32u
#define MAGIC 0x53484d35u
#define PRODUCER_PAUSE_MS 60u
#define DEFAULT_CONSUMER_PAUSE_MS 500u

// Заголовок блока с массивом чисел.
typedef struct {
    uint32_t count;
    uint32_t next;
    uint32_t capacity;
    uint32_t reserved;
} Block;

// Общий заголовок разделяемой памяти.
typedef struct {
    uint32_t magic;
    uint32_t used;
    uint32_t first;
    uint32_t last;
    uint32_t total;
    uint32_t processed;
    uint32_t finished;
    uint32_t producer_pid;
    uint32_t active_consumers;
} Shared;

static volatile sig_atomic_t stop_requested = 0;
static void on_signal(int sig) { (void)sig; stop_requested = 1; }

static void pause_ms(unsigned ms) {
    struct timespec ts = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR && !stop_requested) {}
}

// Захват семафора для исключения одновременного доступа.
static int lock_sem(sem_t *sem) {
    while (sem_wait(sem) < 0) {
        if (errno == EINTR) {
            if (stop_requested) return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

static int unlock_sem(sem_t *sem) { return sem_post(sem); }
static uint32_t align4(uint32_t n) { return (n + 3u) & ~3u; }
// Получение адреса блока по смещению в общей памяти.
static Block *block_at(Shared *s, uint32_t offset) {
    return (Block *)((unsigned char *)s + offset);
}
// Проверка границ и корректности блока.
static int valid_block(Shared *s, uint32_t offset) {
    if (offset < sizeof(Shared) || offset > s->used || s->used - offset < sizeof(Block)) return 0;
    Block *b = block_at(s, offset);
    return b->capacity >= 1 && b->capacity <= MAX_VALUES &&
           b->count <= b->capacity &&
           s->used - offset >= sizeof(Block) + b->capacity * sizeof(int32_t);
}

static void producer(void) {
    // Создание разделяемой памяти и именованного семафора.
    int fd = shm_open(SHM_NAME, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) { perror("shm_open (producer already running or stale object)"); exit(EXIT_FAILURE); }
    if (ftruncate(fd, SHM_BYTES) < 0) {
        perror("ftruncate"); close(fd); shm_unlink(SHM_NAME); exit(EXIT_FAILURE);
    }
    Shared *s = mmap(NULL, SHM_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (s == MAP_FAILED) { perror("mmap"); shm_unlink(SHM_NAME); exit(EXIT_FAILURE); }
    sem_t *sem = sem_open(SEM_NAME, O_CREAT | O_EXCL, 0600, 1);
    if (sem == SEM_FAILED) {
        perror("sem_open (stale semaphore?)"); munmap(s, SHM_BYTES);
        shm_unlink(SHM_NAME); exit(EXIT_FAILURE);
    }
    // Инициализация общей памяти.
    memset(s, 0, SHM_BYTES);
    s->used = align4((uint32_t)sizeof(Shared));
    s->producer_pid = (uint32_t)getpid();
    s->magic = MAGIC;
    srand((unsigned)(time(NULL) ^ getpid()));
    printf("Producer PID %ld started. Shared memory: %u bytes.\n", (long)getpid(), SHM_BYTES);
    fflush(stdout);

    while (!stop_requested) {
        if (lock_sem(sem) < 0) { if (!stop_requested) perror("sem_wait"); break; }
        uint32_t available = SHM_BYTES - s->used;
        if (available < sizeof(Block) + sizeof(int32_t)) {
            s->finished = 1;
            unlock_sem(sem);
            printf("Memory full. Waiting for consumers...\n");
            break;
        }
        // Формирование массива случайных чисел.
        uint32_t n = 1u + (uint32_t)(rand() % MAX_VALUES);
        uint32_t max_fit = (available - (uint32_t)sizeof(Block)) / sizeof(int32_t);
        if (n > max_fit) n = max_fit;
        uint32_t offset = s->used;
        Block *b = block_at(s, offset);
        b->count = n;
        b->capacity = n;
        b->next = 0;
        b->reserved = 0;
        int32_t *values = (int32_t *)(b + 1);
        for (uint32_t i = 0; i < n; i++) values[i] = (int32_t)(rand() % 2001) - 1000;
        // Добавление блока в связный список по смещениям.
        if (s->last) block_at(s, s->last)->next = offset;
        else s->first = offset;
        s->last = offset;
        s->used += (uint32_t)sizeof(Block) + n * sizeof(int32_t);
        ++s->total;
        printf("Produced set #%u: %u numbers, offset %u, used %u/%u\n",
               s->total, n, offset, s->used, SHM_BYTES);
        fflush(stdout);
        unlock_sem(sem);
        pause_ms(PRODUCER_PAUSE_MS);
    }
    // Ожидание обработки всех созданных наборов.
    if (lock_sem(sem) == 0) { s->finished = 1; unlock_sem(sem); }
    while (!stop_requested) {
        if (lock_sem(sem) < 0) break;
        uint32_t done = s->processed, total = s->total;
        unlock_sem(sem);
        if (done == total) { printf("All %u sets processed.\n", total); break; }
        pause_ms(PRODUCER_PAUSE_MS);
    }
    // Ожидание отключения потребителей перед удалением объектов POSIX IPC.
    while (!stop_requested) {
        if (lock_sem(sem) < 0) break;
        uint32_t active = s->active_consumers;
        unlock_sem(sem);
        if (active == 0) break;
        pause_ms(PRODUCER_PAUSE_MS);
    }
    // Освобождение ресурсов производителя.
    printf("Producer cleaning up POSIX IPC resources.\n");
    munmap(s, SHM_BYTES);
    sem_close(sem);
    sem_unlink(SEM_NAME);
    shm_unlink(SHM_NAME);
}

static void consumer(unsigned delay_ms) {
    // Подключение к существующей памяти и семафору.
    int fd = shm_open(SHM_NAME, O_RDWR, 0600);
    if (fd < 0) { perror("shm_open (start producer first)"); exit(EXIT_FAILURE); }
    Shared *s = mmap(NULL, SHM_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (s == MAP_FAILED) { perror("mmap"); exit(EXIT_FAILURE); }
    sem_t *sem = sem_open(SEM_NAME, 0);
    if (sem == SEM_FAILED) { perror("sem_open"); munmap(s, SHM_BYTES); exit(EXIT_FAILURE); }
    if (lock_sem(sem) < 0) { perror("sem_wait"); sem_close(sem); munmap(s, SHM_BYTES); exit(EXIT_FAILURE); }
    if (s->magic != MAGIC) {
        fprintf(stderr, "Invalid shared memory format.\n");
        unlock_sem(sem); sem_close(sem); munmap(s, SHM_BYTES); exit(EXIT_FAILURE);
    }
    ++s->active_consumers;
    unlock_sem(sem);
    printf("Consumer PID %ld started. Delay: %u ms.\n", (long)getpid(), delay_ms);
    fflush(stdout);
    while (!stop_requested) {
        if (lock_sem(sem) < 0) { if (!stop_requested) perror("sem_wait"); break; }
        // Поиск первого необработанного блока.
        uint32_t offset = s->first, index = 0;
        int corrupt = 0;
        while (offset) {
            if (!valid_block(s, offset)) { corrupt = 1; break; }
            Block *b = block_at(s, offset);
            ++index;
            if (b->count) {
                int32_t *values = (int32_t *)(b + 1);
                // Поиск минимального и максимального значений.
                int32_t min = values[0], max = values[0];
                uint32_t n = b->count;
                for (uint32_t i = 1; i < n; i++) {
                    if (values[i] < min) min = values[i];
                    if (values[i] > max) max = values[i];
                }
                // Пометка блока как обработанного.
                b->count = 0;
                ++s->processed;
                printf("Consumer %ld: set #%u, count=%u, min=%d, max=%d\n",
                       (long)getpid(), index, n, min, max);
                fflush(stdout);
                break;
            }
            if (b->next && b->next <= offset) { corrupt = 1; break; }
            offset = b->next;
        }
        int finished = s->finished && s->processed == s->total;
        unlock_sem(sem);
        if (corrupt) { fprintf(stderr, "Corrupted linked blocks.\n"); break; }
        if (finished) { printf("Consumer %ld: all sets processed.\n", (long)getpid()); break; }
        pause_ms(delay_ms);
    }
    // Отключение потребителя от общих ресурсов.
    if (lock_sem(sem) == 0) {
        if (s->active_consumers) --s->active_consumers;
        unlock_sem(sem);
    }
    munmap(s, SHM_BYTES);
    sem_close(sem);
    printf("Consumer %ld stopped.\n", (long)getpid());
}

int main(int argc, char **argv) {
    // Проверка аргументов командной строки.
    unsigned delay_ms = DEFAULT_CONSUMER_PAUSE_MS;
    if (argc < 2 || argc > 3 ||
        (strcmp(argv[1], "-p") && strcmp(argv[1], "-c")) ||
        (!strcmp(argv[1], "-p") && argc != 2)) {
        fprintf(stderr, "Usage: %s -p | -c [delay_ms]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (!strcmp(argv[1], "-c") && argc == 3) {
        char *end = NULL;
        errno = 0;
        unsigned long value = strtoul(argv[2], &end, 10);
        if (errno || end == argv[2] || *end || value < 10 || value > 10000) {
            fprintf(stderr, "Consumer delay must be 10..10000 ms.\n");
            return EXIT_FAILURE;
        }
        delay_ms = (unsigned)value;
    }
    // Настройка корректного завершения по сигналам.
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    if (!strcmp(argv[1], "-p")) producer();
    else consumer(delay_ms);
    return 0;
}
