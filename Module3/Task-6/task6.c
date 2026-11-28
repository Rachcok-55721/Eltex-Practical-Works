#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_PORT 37006
#define MAX_NAME 31
#define MAX_TEXT 900
#define MAX_PACKET 1100

// Флаг завершения работы по сигналу.
static volatile sig_atomic_t stop_requested = 0;
static void handle_signal(int sig) { (void)sig; stop_requested = 1; }

// Формирование и отправка UDP-датаграммы.
static int send_packet(int fd, const struct sockaddr_in *dest, char type,
                       unsigned long long id, const char *name, const char *text) {
    char packet[MAX_PACKET];
    int n = snprintf(packet, sizeof(packet), "UDPCHAT1|%c|%llu|%s|%s", type, id, name, text);
    if (n < 0 || (size_t)n >= sizeof(packet)) return -1;
    ssize_t sent = sendto(fd, packet, (size_t)n, 0,
                          (const struct sockaddr *)dest, sizeof(*dest));
    return sent == n ? 0 : -1;
}

// Проверка номера порта.
static int parse_port(const char *s, unsigned short *port) {
    char *end = NULL;
    errno = 0;
    unsigned long v = strtoul(s, &end, 10);
    if (errno || end == s || *end || v == 0 || v > 65535) return -1;
    *port = (unsigned short)v;
    return 0;
}

int main(int argc, char **argv) {
    // Проверка аргументов командной строки.
    if (argc < 2 || argc > 4) {
        fprintf(stderr, "Usage: %s <name> [port] [broadcast_ip]\n", argv[0]);
        fprintf(stderr, "Example: %s Alice 37006 255.255.255.255\n", argv[0]);
        return EXIT_FAILURE;
    }
    const char *name = argv[1];
    size_t name_len = strlen(name);
    if (name_len == 0 || name_len > MAX_NAME || strpbrk(name, "|\r\n")) {
        fprintf(stderr, "Name must be 1..%d characters without | or newlines.\n", MAX_NAME);
        return EXIT_FAILURE;
    }
    unsigned short port = DEFAULT_PORT;
    if (argc >= 3 && parse_port(argv[2], &port) != 0) {
        fprintf(stderr, "Invalid port.\n");
        return EXIT_FAILURE;
    }
    // Настройка широковещательного адреса.
    const char *broadcast_ip = argc >= 4 ? argv[3] : "255.255.255.255";
    struct sockaddr_in dest = {0};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(port);
    if (inet_pton(AF_INET, broadcast_ip, &dest.sin_addr) != 1) {
        fprintf(stderr, "Invalid broadcast IPv4 address.\n");
        return EXIT_FAILURE;
    }
    // Создание UDP-сокета и разрешение широковещательной отправки.
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { perror("socket"); return EXIT_FAILURE; }
    int enabled = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &enabled, sizeof(enabled)) < 0) {
        perror("setsockopt"); close(fd); return EXIT_FAILURE;
    }
#ifdef SO_REUSEPORT
    /* Позволяет нескольким клиентам слушать один порт на одном Linux-хосте. */
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &enabled, sizeof(enabled)) < 0)
        perror("setsockopt SO_REUSEPORT (nonfatal)");
#endif
    // Привязка сокета к локальному порту.
    struct sockaddr_in local = {0};
    local.sin_family = AF_INET;
    local.sin_port = htons(port);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
        perror("bind"); close(fd); return EXIT_FAILURE;
    }
    // Обработка сигналов завершения.
    struct sigaction sa = {0};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    // Идентификатор клиента на основе PID и времени запуска.
    unsigned long long id = ((unsigned long long)(unsigned)getpid() << 32) ^
                            (unsigned long long)time(NULL);
    printf("UDP chat: %s | port %u | broadcast %s\n", name, port, broadcast_ip);
    printf("Type a message, or /exit to leave.\n");
    fflush(stdout);
    // Уведомление участников о подключении.
    if (send_packet(fd, &dest, 'J', id, name, "") != 0)
        perror("send JOIN");

    // Ожидание данных из сети и ввода с клавиатуры.
    struct pollfd fds[2] = {{.fd = fd, .events = POLLIN},
                            {.fd = STDIN_FILENO, .events = POLLIN}};
    char line[MAX_TEXT + 2];
    while (!stop_requested) {
        int ready = poll(fds, 2, 500);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("poll"); break;
        }
        // Приём и разбор входящей датаграммы.
        if (fds[0].revents & POLLIN) {
            char buf[MAX_PACKET + 1];
            struct sockaddr_in sender = {0};
            socklen_t sender_len = sizeof(sender);
            ssize_t n = recvfrom(fd, buf, MAX_PACKET, 0,
                                 (struct sockaddr *)&sender, &sender_len);
            if (n < 0) { if (errno != EINTR) perror("recvfrom"); }
            else {
                buf[n] = '\0';
                /* Формат: UDPCHAT1|тип|идентификатор|имя|текст */
                char *save = NULL;
                char *tag = strtok_r(buf, "|", &save);
                char *type = strtok_r(NULL, "|", &save);
                char *sid = strtok_r(NULL, "|", &save);
                char *peer = strtok_r(NULL, "|", &save);
                char *message = save ? save : "";
                if (tag && type && sid && peer && strcmp(tag, "UDPCHAT1") == 0 &&
                    strlen(type) == 1 && strlen(peer) <= MAX_NAME &&
                    !strpbrk(peer, "\r\n")) {
                    char *end = NULL;
                    errno = 0;
                    unsigned long long peer_id = strtoull(sid, &end, 10);
                    // Игнорирование собственных сообщений и обработка событий чата.
                    if (!errno && end != sid && *end == '\0' && peer_id != id) {
                        if (type[0] == 'J') printf("\n[+] %s joined the chat\n", peer);
                        else if (type[0] == 'L') printf("\n[-] %s left the chat\n", peer);
                        else if (type[0] == 'M') printf("\n%s: %s\n", peer, message);
                        fflush(stdout);
                    }
                }
            }
        }
        // Чтение и отправка сообщения пользователя.
        if (fds[1].revents & (POLLIN | POLLHUP)) {
            if (!fgets(line, sizeof(line), stdin)) break;
            size_t len = strlen(line);
            if (len && line[len - 1] == '\n') line[--len] = '\0';
            else if (len == sizeof(line) - 1) {
                int ch;
                while ((ch = getchar()) != '\n' && ch != EOF) {}
                fprintf(stderr, "Message too long (max %d characters).\n", MAX_TEXT);
                continue;
            }
            if (strcmp(line, "/exit") == 0) break;
            if (len == 0) continue;
            if (send_packet(fd, &dest, 'M', id, name, line) != 0)
                perror("send message");
        }
    }
    // Уведомление о выходе и закрытие сокета.
    if (send_packet(fd, &dest, 'L', id, name, "") != 0)
        perror("send LEAVE");
    close(fd);
    puts("Disconnected.");
    return EXIT_SUCCESS;
}

