#define _POSIX_C_SOURCE 200809L
#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/select.h>

// Данные клиента: сокет, имя и буферы обмена.
typedef struct { int fd; char name[NAME_SIZE]; InBuf in; OutBuf out; } Peer;
static Peer peers[MAX_CLIENTS];
static volatile sig_atomic_t running=1;
// Обработчик сигнала завершения сервера.
static void stop_server(int s) { (void)s; running=0; }
// Перевод сокета в неблокирующий режим.
static int nonblock(int fd) { int f=fcntl(fd,F_GETFL,0); return f<0?-1:fcntl(fd,F_SETFL,f|O_NONBLOCK); }
// Добавление сообщения в очереди всех участников, кроме отправителя.
static void broadcast(char type, const void *data, uint32_t len, int exclude) {
    for(int i=0;i<MAX_CLIENTS;i++) if(peers[i].fd>=0 && peers[i].name[0] && i!=exclude) {
        if(enqueue(&peers[i].out,type,data,len)<0) {
            fprintf(stderr,"Output queue full for %s; disconnecting\n",peers[i].name);
            close(peers[i].fd); peers[i].fd=-1; peers[i].name[0]=0;
        }
    }
}
// Отключение клиента и уведомление остальных участников.
static void remove_peer(int i) {
    if(peers[i].fd<0) return;
    if(peers[i].name[0]) {
        printf("[-] %s left\n",peers[i].name);
        broadcast('L',peers[i].name,(uint32_t)strlen(peers[i].name),i);
    }
    close(peers[i].fd); peers[i].fd=-1; peers[i].name[0]=0;
    peers[i].in.len=peers[i].out.len=0;
}
// Проверка и обработка полученного кадра.
static int handle_frame(int i, char type, const unsigned char *p, uint32_t n) {
    Peer *c=&peers[i];
    // Первый кадр должен содержать имя нового участника.
    if(!c->name[0]) {
        if(type!='J'||n==0||n>=NAME_SIZE) return -1;
        for(uint32_t k=0;k<n;k++) if(p[k]<33||p[k]>126||p[k]=='/'||p[k]=='\\') return -1;
        for(int k=0;k<MAX_CLIENTS;k++) if(k!=i&&peers[k].fd>=0&&strlen(peers[k].name)==n&&!memcmp(peers[k].name,p,n)) return -1;
        memcpy(c->name,p,n); c->name[n]=0;
        printf("[+] %s joined\n",c->name);
        broadcast('J',c->name,n,i);
        return 0;
    }
    if(type=='L') return -1;
    if(type!='T'&&type!='B'&&type!='C'&&type!='E') return -1;
    if((type=='T'||type=='B')&&n==0) return -1;
    if(type=='B') {
        if(n>120) return -1;
        for(uint32_t k=0;k<n;k++) if(p[k]=='/'||p[k]=='\\'||(p[k]=='.'&&k+1<n&&p[k+1]=='.')||p[k]<32) return -1;
    }
    if(n+NAME_SIZE>MAX_PAYLOAD) return -1;
    // Добавляем имя отправителя к пересылаемым данным.
    unsigned char payload[MAX_PAYLOAD];
    memset(payload,0,NAME_SIZE); memcpy(payload,c->name,strlen(c->name));
    memcpy(payload+NAME_SIZE,p,n);
    broadcast(type,payload,n+NAME_SIZE,i);
    return 0;
}
int main(int argc,char **argv) {
    int port=PORT;
    if(argc>2) { fprintf(stderr,"Usage: %s [port]\n",argv[0]); return 1; }
    if(argc==2) { char *end; long v=strtol(argv[1],&end,10); if(*end||v<1024||v>65535) return 1; port=(int)v; }
    signal(SIGINT,stop_server); signal(SIGTERM,stop_server); signal(SIGPIPE,SIG_IGN);
    for(int i=0;i<MAX_CLIENTS;i++) peers[i].fd=-1;
    // Создание TCP-сокета сервера.
    int listener=socket(AF_INET,SOCK_STREAM,0); if(listener<0) {perror("socket");return 1;}
    int yes=1; setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes));
    struct sockaddr_in a={0}; a.sin_family=AF_INET; a.sin_port=htons((uint16_t)port); a.sin_addr.s_addr=htonl(INADDR_ANY);
    if(bind(listener,(struct sockaddr*)&a,sizeof(a))<0||listen(listener,16)<0||nonblock(listener)<0) {perror("server setup");close(listener);return 1;}
    printf("TCP chat server on port %d (select)\n",port); fflush(stdout);
    // Основной цикл мультиплексирования через select.
    while(running) {
        fd_set rd,wr; FD_ZERO(&rd); FD_ZERO(&wr); FD_SET(listener,&rd); int maxfd=listener;
        for(int i=0;i<MAX_CLIENTS;i++) if(peers[i].fd>=0) {
            int fd=peers[i].fd; FD_SET(fd,&rd); if(peers[i].out.len) FD_SET(fd,&wr); if(fd>maxfd) maxfd=fd;
        }
        struct timeval tv={1,0}; int r=select(maxfd+1,&rd,&wr,NULL,&tv);
        if(r<0) {if(errno==EINTR) continue;perror("select");break;}
        // Принимаем новые подключения и ищем свободное место.
        if(FD_ISSET(listener,&rd)) for(;;) {
            int fd=accept(listener,NULL,NULL); if(fd<0) {if(errno!=EAGAIN&&errno!=EWOULDBLOCK) perror("accept");break;}
            int slot=-1;for(int i=0;i<MAX_CLIENTS;i++) if(peers[i].fd<0) {slot=i;break;}
            if(slot<0||fd>=FD_SETSIZE||nonblock(fd)<0) {close(fd);continue;}
            peers[slot].fd=fd;peers[slot].name[0]=0;peers[slot].in.len=peers[slot].out.len=0;
        }
        for(int i=0;i<MAX_CLIENTS;i++) if(peers[i].fd>=0) {
            Peer *c=&peers[i]; int fd=c->fd;
            // Читаем данные и извлекаем полные кадры из буфера.
            if(FD_ISSET(fd,&rd)) {
                ssize_t n=recv(fd,c->in.data+c->in.len,IN_CAP-c->in.len,0);
                if(n<=0) {if(n==0||(errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR)) remove_peer(i);}
                else {
                    c->in.len+=(size_t)n;
                    unsigned char payload[MAX_PAYLOAD];char type;uint32_t z;int status;
                    while(c->fd>=0&&(status=next_frame(&c->in,&type,payload,&z))>0) if(handle_frame(i,type,payload,z)<0) {remove_peer(i);break;}
                    if(c->fd>=0&&(status<0||c->in.len==IN_CAP)) remove_peer(i);
                }
            }
            // Отправляем накопленные данные с учётом частичной записи.
            if(c->fd>=0&&FD_ISSET(fd,&wr)&&c->out.len) {
                ssize_t n=send(fd,c->out.data,c->out.len,MSG_NOSIGNAL);
                if(n>0) {memmove(c->out.data,c->out.data+n,c->out.len-(size_t)n);c->out.len-=(size_t)n;}
                else if(n<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR) remove_peer(i);
            }
        }
    }
    // Закрываем оставшиеся соединения.
    for(int i=0;i<MAX_CLIENTS;i++) if(peers[i].fd>=0) close(peers[i].fd);
    close(listener);puts("Server stopped.");return 0;
}
