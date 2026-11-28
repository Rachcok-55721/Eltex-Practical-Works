#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <linux/if_ether.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <netinet/ip.h>
#include <netinet/udp.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

// Порты фильтрации и размер буфера.
#define CHAT_PORT 37006
#define DNS_PORT 53
#define BUFFER_SIZE 65536

static volatile sig_atomic_t stop_capture = 0;

// Сигнал устанавливает флаг остановки захвата.
static void on_sigint(int sig) {
    (void)sig;
    stop_capture = 1;
}

// Время с начала захвата по монотонным часам.
static double seconds_since(const struct timespec *start) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (now.tv_sec - start->tv_sec) +
           (now.tv_nsec - start->tv_nsec) / 1000000000.0;
}

// Преобразование MAC-адреса в строку.
static void mac_string(const unsigned char *mac, char *out, size_t size) {
    snprintf(out, size, "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void usage(const char *name) {
    fprintf(stderr, "Usage: sudo %s <chat|dns> <interface> [output.txt]\n", name);
    fprintf(stderr, "Example: sudo %s chat enp0s3 chat_capture.txt\n", name);
    fprintf(stderr, "Example: sudo %s dns enp0s3 dns_capture.txt\n", name);
    fprintf(stderr, "Interface can be 'all' to listen on all interfaces (Ethernet frames only).\n");
}

int main(int argc, char **argv) {
    if (argc < 3 || argc > 4) {
        usage(argv[0]);
        return 1;
    }

    // Выбор фильтра по аргументу запуска.
    int port;
    if (strcmp(argv[1], "chat") == 0) port = CHAT_PORT;
    else if (strcmp(argv[1], "dns") == 0) port = DNS_PORT;
    else {
        usage(argv[0]);
        return 1;
    }

    // Получаем индекс сетевого интерфейса.
    int ifindex = 0;
    if (strcmp(argv[2], "all") != 0) {
        unsigned int idx = if_nametoindex(argv[2]);
        if (idx == 0) {
            perror("Unknown interface");
            return 1;
        }
        ifindex = (int)idx;
    }

    // При необходимости открываем файл для результатов.
    FILE *output = NULL;
    if (argc == 4) {
        output = fopen(argv[3], "w");
        if (!output) {
            perror("fopen");
            return 1;
        }
    }

    // AF_PACKET позволяет читать Ethernet-кадры вместе с MAC-адресами.
    int sock = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    if (sock < 0) {
        perror("socket (run with sudo)");
        if (output) fclose(output);
        return 1;
    }

    // Привязка сокета к выбранному интерфейсу.
    if (ifindex != 0) {
        struct sockaddr_ll addr;
        memset(&addr, 0, sizeof(addr));
        addr.sll_family = AF_PACKET;
        addr.sll_protocol = htons(ETH_P_ALL);
        addr.sll_ifindex = ifindex;
        if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            perror("bind");
            close(sock);
            if (output) fclose(output);
            return 1;
        }
    }

    // Настройка обработки сигналов завершения.
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    unsigned char buffer[BUFFER_SIZE];
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    unsigned long count = 0;

    printf("Filter: %s (UDP port %d) | Interface: %s\n", argv[1], port, argv[2]);
    printf("Capture started. Press Ctrl+C to stop.\n");
    fflush(stdout);

    // Ожидаем поступления кадров без активного опроса.
    struct pollfd pfd = {.fd = sock, .events = POLLIN};
    while (!stop_capture) {
        int ready = poll(&pfd, 1, 500);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("poll");
            break;
        }
        if (ready == 0 || !(pfd.revents & POLLIN)) continue;

        // Читаем очередной Ethernet-кадр.
        ssize_t n = recvfrom(sock, buffer, sizeof(buffer), 0, NULL, NULL);
        if (n < 0) {
            if (errno == EINTR) continue;
            perror("recvfrom");
            break;
        }

        // Разбираем Ethernet, IPv4 и UDP; остальные протоколы пропускаем.
        if ((size_t)n < ETH_HLEN) continue;
        const struct ethhdr *eth = (const struct ethhdr *)buffer;
        size_t offset = ETH_HLEN;
        uint16_t ether_type = ntohs(eth->h_proto);
        // Поддержка одного или нескольких VLAN-тегов 802.1Q / 802.1ad.
        while (ether_type == 0x8100 || ether_type == 0x88a8) {
            if ((size_t)n < offset + 4) break;
            uint16_t next_type;
            memcpy(&next_type, buffer + offset + 2, sizeof(next_type));
            ether_type = ntohs(next_type);
            offset += 4;
        }
        if (ether_type != ETH_P_IP || (size_t)n < offset + sizeof(struct iphdr)) continue;

        // Проверяем IPv4 и вычисляем длину IP-заголовка.
        const struct iphdr *ip = (const struct iphdr *)(buffer + offset);
        if (ip->version != 4 || ip->ihl < 5 || ip->protocol != IPPROTO_UDP) continue;
        size_t ip_len = (size_t)ip->ihl * 4;
        if ((size_t)n < offset + ip_len + sizeof(struct udphdr)) continue;
        // Фрагменты без UDP-заголовка нельзя фильтровать по портам.
        if ((ntohs(ip->frag_off) & 0x1fff) != 0) continue;
        if (ntohs(ip->tot_len) < ip_len + sizeof(struct udphdr)) continue;

        // Фильтруем UDP-пакеты по порту отправителя или получателя.
        const struct udphdr *udp = (const struct udphdr *)(buffer + offset + ip_len);
        unsigned int src_port = ntohs(udp->source);
        unsigned int dst_port = ntohs(udp->dest);
        if (src_port != (unsigned int)port && dst_port != (unsigned int)port) continue;
        if (ntohs(udp->len) < sizeof(struct udphdr)) continue;

        // Преобразуем сетевые адреса в читаемый вид.
        char src_mac[18], dst_mac[18], src_ip[INET_ADDRSTRLEN], dst_ip[INET_ADDRSTRLEN];
        mac_string(eth->h_source, src_mac, sizeof(src_mac));
        mac_string(eth->h_dest, dst_mac, sizeof(dst_mac));
        struct in_addr src_addr = {.s_addr = ip->saddr};
        struct in_addr dst_addr = {.s_addr = ip->daddr};
        if (!inet_ntop(AF_INET, &src_addr, src_ip, sizeof(src_ip)) ||
            !inet_ntop(AF_INET, &dst_addr, dst_ip, sizeof(dst_ip))) continue;

        // Формируем строку результата и сохраняем её.
        ++count;
        double elapsed = seconds_since(&start);
        char line[512];
        snprintf(line, sizeof(line),
                 "#%lu  +%.6f s  MAC %s -> %s  IP %s:%u -> %s:%u  UDP length=%u\n",
                 count, elapsed, src_mac, dst_mac, src_ip, src_port,
                 dst_ip, dst_port, ntohs(udp->len));
        fputs(line, stdout);
        if (output) {
            fputs(line, output);
            fflush(output);
        }
    }

    // Выводим итог и освобождаем ресурсы.
    printf("\nCapture finished. UDP packets captured: %lu\n", count);
    if (output) {
        fprintf(output, "Capture finished. UDP packets captured: %lu\n", count);
        fclose(output);
        printf("Saved to: %s\n", argv[3]);
    }
    close(sock);
    return 0;
}
