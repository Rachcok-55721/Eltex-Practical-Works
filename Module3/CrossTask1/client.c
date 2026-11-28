#define _POSIX_C_SOURCE 200809L
#include "common.h"
#include <signal.h>
#include <poll.h>
#include <time.h>
// Флаг завершения устанавливается обработчиком сигнала.
static volatile sig_atomic_t stop;
static void on_signal(int sig){(void)sig;stop=1;}
int main(int argc,char **argv){
    // Проверяем IP сервера и номера портов из аргументов.
    struct in_addr server;
    uint16_t local,port=SERVER_PORT;
    if(argc<3 || argc>4 || inet_pton(AF_INET,argv[1],&server)!=1 ||
       parse_port(argv[2],&local) || (argc==4 && parse_port(argv[3],&port)) || local==port){
        fprintf(stderr,"Usage: sudo %s <server_ip> <client_port> [server_port]\n",argv[0]);return 1;
    }
    // Обрабатываем SIGINT и SIGTERM для штатного выхода.
    struct sigaction sa={0};sa.sa_handler=on_signal;sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,&sa,NULL);sigaction(SIGTERM,&sa,NULL);
    int fd=raw_socket();if(fd<0){perror("raw socket");return 1;}
    setvbuf(stdin,NULL,_IONBF,0);
    printf("Echo client: port %u. Type /exit to quit.\n",(unsigned)local);fflush(stdout);
    struct pollfd p[2]={{.fd=fd,.events=POLLIN},{.fd=STDIN_FILENO,.events=POLLIN}};
    // Ожидаем сетевые данные и ввод пользователя одновременно.
    while(!stop){
        int r=poll(p,2,500);
        if(r<0){if(errno==EINTR)continue;perror("poll");break;}
        if(p[0].revents&(POLLERR|POLLHUP|POLLNVAL))break;
        // Принимаем только ответы нужного сервера на наш порт.
        if(p[0].revents&POLLIN){
            Message m;r=receive_packet(fd,&m);
            if(r<0 && errno!=EINTR){perror("recvfrom");break;}
            if(r>0 && m.ip.s_addr==server.s_addr && m.src==port && m.dst==local && m.type==REPLY){
                printf("Server: %s\n",m.text);fflush(stdout);
            }
        }
        // Читаем сообщение с клавиатуры и проверяем команду выхода.
        if(p[1].revents&(POLLIN|POLLHUP)){
            char text[MAX_TEXT+2];
            if(!fgets(text,sizeof(text),stdin))break;
            size_t n=strcspn(text,"\n");
            if(text[n]=='\n')text[n]=0;
            else if(n>MAX_TEXT){int c;while((c=getchar())!='\n' && c!=EOF){};puts("Message too long");continue;}
            if(!strcmp(text,"/exit"))break;
            if(*text && send_packet(fd,server,local,port,DATA,text))perror("sendto");
        }
        if(p[1].revents&(POLLERR|POLLNVAL))break;
    }
    // Уведомляем сервер о выходе и ограниченное время ждём подтверждение.
    if(send_packet(fd,server,local,port,QUIT,""))perror("send close");
    // Используем монотонные часы для тайм-аута подтверждения.
    struct timespec start,now;clock_gettime(CLOCK_MONOTONIC,&start);
    int ack=0;
    do {
        struct pollfd q={.fd=fd,.events=POLLIN};
        if(poll(&q,1,100)>0 && (q.revents&POLLIN)){
            Message m;int r=receive_packet(fd,&m);
            if(r>0 && m.ip.s_addr==server.s_addr && m.src==port && m.dst==local && m.type==CLOSED){ack=1;break;}
            if(r>0 && m.ip.s_addr==server.s_addr && m.src==port && m.dst==local && m.type==REPLY)printf("Server: %s\n",m.text);
        }
        clock_gettime(CLOCK_MONOTONIC,&now);
    }while((now.tv_sec-start.tv_sec)*1000+(now.tv_nsec-start.tv_nsec)/1000000<1000);
    puts(ack?"Disconnected (confirmed).":"Disconnected (no confirmation).");
    close(fd);return 0;
}
