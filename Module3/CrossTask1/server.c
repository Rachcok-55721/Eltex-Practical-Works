#define _POSIX_C_SOURCE 200809L
#include "common.h"
#include <signal.h>
#include <poll.h>
#include <inttypes.h>

// Элемент списка хранит адрес, порт и счётчик клиента.
typedef struct Client {
    struct in_addr ip;
    uint16_t port;
    uint64_t count;
    struct Client *next;
} Client;
// Флаг штатного завершения сервера.
static volatile sig_atomic_t stop;
static void on_signal(int sig) { (void)sig; stop=1; }

// Ищем клиента по паре IP-адрес и UDP-порт.
static Client **find_client(Client **head, struct in_addr ip, uint16_t port) {
    while (*head && ((*head)->ip.s_addr != ip.s_addr || (*head)->port != port))
        head=&(*head)->next;
    return head;
}
int main(int argc, char **argv) {
    uint16_t port=SERVER_PORT;
    if (argc>2 || (argc==2 && parse_port(argv[1],&port))) {
        fprintf(stderr,"Usage: sudo %s [server_port]\n",argv[0]); return 1;
    }
    // Настраиваем обработку сигналов завершения.
    struct sigaction sa={0}; sa.sa_handler=on_signal; sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,&sa,NULL); sigaction(SIGTERM,&sa,NULL);
    int fd=raw_socket(); if(fd<0){perror("raw socket");return 1;}
    Client *head=NULL;
    printf("Echo server: UDP port %u\n",(unsigned)port); fflush(stdout);
    struct pollfd p={.fd=fd,.events=POLLIN};
    // Ожидаем входящие пакеты через poll.
    while(!stop) {
        int r=poll(&p,1,500);
        if(r<0){if(errno==EINTR)continue;perror("poll");break;}
        if(!r)continue;
        if(p.revents&(POLLERR|POLLHUP|POLLNVAL))break;
        if(!(p.revents&POLLIN))continue;
        Message m; r=receive_packet(fd,&m);
        if(r<0){if(errno==EINTR)continue;perror("recvfrom");break;}
        // Отбираем запросы, адресованные порту сервера.
        if(!r || m.dst!=port || !m.src || (m.type!=DATA && m.type!=QUIT))continue;
        Client **slot=find_client(&head,m.ip,m.src);
        char ip[INET_ADDRSTRLEN]; inet_ntop(AF_INET,&m.ip,ip,sizeof(ip));
        // При выходе удаляем запись клиента вместе со счётчиком.
        if(m.type==QUIT){
            if(*slot){Client *old=*slot; *slot=old->next; free(old);}
            if(send_packet(fd,m.ip,port,m.src,CLOSED,""))perror("send close ack");
            printf("%s:%u disconnected\n",ip,(unsigned)m.src); fflush(stdout); continue;
        }
        if(strlen(m.text)>MAX_TEXT)continue;
        // Создаём запись для нового клиента с нулевым счётчиком.
        if(!*slot){
            *slot=calloc(1,sizeof(**slot)); if(!*slot){perror("calloc");break;}
            (*slot)->ip=m.ip; (*slot)->port=m.src;
        }
        // Увеличиваем счётчик и добавляем его к тексту ответа.
        char reply[MAX_DATA];
        snprintf(reply,sizeof(reply),"%s %" PRIu64,m.text,++(*slot)->count);
        if(send_packet(fd,m.ip,port,m.src,REPLY,reply))perror("sendto");
        printf("%s:%u -> %s\n",ip,(unsigned)m.src,reply); fflush(stdout);
    }
    // Освобождаем список клиентов перед выходом.
    while(head){Client *old=head;head=head->next;free(old);}
    close(fd); return 0;
}
