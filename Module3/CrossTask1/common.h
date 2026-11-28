#ifndef COMMON_H
#define COMMON_H
#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
// Параметры обмена и типы сообщений протокола.
#define SERVER_PORT 37009
#define MAX_TEXT 900
#define MAX_DATA 1024
#define DATA 1
#define QUIT 2
#define REPLY 3
#define CLOSED 4
#define MAGIC "RE01"

// Поля разобранного UDP-сообщения.
typedef struct {
    struct in_addr ip;
    uint16_t src, dst;
    unsigned char type;
    char text[MAX_DATA];
} Message;

// Проверяем допустимый диапазон портов.
static inline int parse_port(const char *s, uint16_t *p) {
    char *end; errno = 0;
    unsigned long n = strtoul(s, &end, 10);
    if (errno || !*s || *end || n < 1024 || n > 65535) return -1;
    *p = (uint16_t)n; return 0;
}

// Создаём RAW-сокет для протокола UDP.
static inline int raw_socket(void) {
    return socket(AF_INET, SOCK_RAW, IPPROTO_UDP);
}

// Формируем UDP-заголовок вручную, IPv4-заголовок добавляет ядро.
static inline int send_packet(int fd, struct in_addr ip, uint16_t src,
                              uint16_t dst, unsigned char type, const char *text) {
    unsigned char b[8 + 5 + MAX_DATA] = {0}; // буфер где сформирован пакет
    size_t n = strlen(text);
    if (n >= MAX_DATA) { errno = EMSGSIZE; return -1; }
    // Записываем порты и длину UDP в сетевом порядке байтов.
    uint16_t v = htons(src); memcpy(b, &v, 2);
    v = htons(dst); memcpy(b+2, &v, 2);
    v = htons((uint16_t)(13+n)); memcpy(b+4, &v, 2);
    // Нулевая контрольная сумма UDP допустима для IPv4.
    // Добавляем идентификатор протокола, тип и текст.
    memcpy(b+8, MAGIC, 4); b[12] = type;
    memcpy(b+13, text, n);
    struct sockaddr_in addr = {.sin_family=AF_INET, .sin_addr=ip};
    return sendto(fd,b,13+n,0,(struct sockaddr *)&addr,sizeof(addr)) < 0 ? -1 : 0;
}

// Проверяем границы IPv4 и UDP, затем извлекаем поля сообщения.
static inline int receive_packet(int fd, Message *m) {
    unsigned char b[65536];
    ssize_t n = recvfrom(fd,b,sizeof(b),0,NULL,NULL);
    if (n < 0) return -1;
    if (n < 20 || (b[0] >> 4) != 4 || b[9] != IPPROTO_UDP) return 0;
    // Вычисляем фактическую длину заголовка IPv4.
    size_t h = (b[0] & 15u)*4u;
    if (h < 20 || (size_t)n < h+13) return 0;
    uint16_t v; memcpy(&v,b+2,2); size_t total=ntohs(v);
    if (total > (size_t)n || total < h+13) return 0;
    memcpy(&v,b+6,2); if (ntohs(v)&0x3fff) return 0;
    memcpy(&v,b+h+4,2); size_t len=ntohs(v);
    if (len < 13 || len > total-h || len-13 >= MAX_DATA) return 0;
    // Отбрасываем пакеты другого прикладного протокола.
    if (memcmp(b+h+8,MAGIC,4)) return 0;
    // Извлекаем адрес отправителя, порты и полезные данные.
    memcpy(&m->ip,b+12,4);
    memcpy(&v,b+h,2); m->src=ntohs(v);
    memcpy(&v,b+h+2,2); m->dst=ntohs(v);
    m->type=b[h+12];
    if (memchr(b+h+13,0,len-13)) return 0;
    memcpy(m->text,b+h+13,len-13); m->text[len-13]=0;
    return 1;
}
#endif
