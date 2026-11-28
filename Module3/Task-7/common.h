#ifndef COMMON_H
#define COMMON_H
#include <stdint.h>
#include <stddef.h>
#define PORT 37007
#define MAX_PAYLOAD 4096
#define IN_CAP 16384
#define OUT_CAP (1024*1024)
#define NAME_SIZE 32
#define MAX_CLIENTS 32
/* Кадр: тип (1 байт), длина данных (4 байта, сетевой порядок), данные. */
// Буферы входящих и исходящих данных TCP.
typedef struct { unsigned char data[IN_CAP]; size_t len; } InBuf;
typedef struct { unsigned char data[OUT_CAP]; size_t len; } OutBuf;
// Формирование кадра и добавление его в очередь отправки.
static inline int enqueue(OutBuf *q, char type, const void *p, uint32_t n) {
    if (n > MAX_PAYLOAD || q->len + 5u + n > OUT_CAP) return -1;
    unsigned char *d=q->data+q->len; d[0]=(unsigned char)type;
    // Записываем длину полезной нагрузки в сетевом порядке байтов.
    d[1]=(unsigned char)(n>>24); d[2]=(unsigned char)(n>>16);
    d[3]=(unsigned char)(n>>8); d[4]=(unsigned char)n;
    if(n) __builtin_memcpy(d+5,p,n);
    q->len+=5u+n; return 0;
}
// Извлечение полного кадра из входного буфера.
static inline int next_frame(InBuf *b, char *type, unsigned char *payload, uint32_t *n) {
    if(b->len<5) return 0;
    uint32_t z=((uint32_t)b->data[1]<<24)|((uint32_t)b->data[2]<<16)|((uint32_t)b->data[3]<<8)|b->data[4];
    if(z>MAX_PAYLOAD) return -1;
    if(b->len<5u+z) return 0;
    *type=(char)b->data[0]; *n=z;
    if(z) __builtin_memcpy(payload,b->data+5,z);
    // Сдвигаем оставшиеся данные к началу буфера.
    __builtin_memmove(b->data,b->data+5u+z,b->len-5u-z); b->len-=5u+z;
    return 1;
}
#endif
