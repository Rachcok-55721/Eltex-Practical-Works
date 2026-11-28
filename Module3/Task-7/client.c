#define _POSIX_C_SOURCE 200809L
#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <poll.h>
#include <time.h>
#include <sys/socket.h>
#include <arpa/inet.h>

#define CHUNK 2048
#define MAX_TRANSFERS 32
// Состояние приёма файла от отдельного отправителя.
typedef struct { char name[NAME_SIZE]; FILE *file; char path[256]; } Transfer;
static volatile sig_atomic_t running=1;
// Устанавливаем флаг завершения при получении сигнала.
static void stop_client(int sig) {(void)sig;running=0;}
static void stamp(void) {time_t t=time(NULL);struct tm tm;localtime_r(&t,&tm);printf("[%02d:%02d] ",tm.tm_hour,tm.tm_min);}
static void show(const char *event,const char *name,const char *detail) {putchar('\n');stamp();printf("%s %s %s\n",event,name,detail);fflush(stdout);}
// Проверка допустимости имени участника.
static int valid_name(const char *s) {
    size_t n=strlen(s);if(n<1||n>=NAME_SIZE)return 0;
    for(size_t i=0;i<n;i++)if((unsigned char)s[i]<33||(unsigned char)s[i]>126||s[i]=='/'||s[i]=='\\')return 0;
    return 1;
}
// Замена недопустимых символов в имени файла.
static void safe_filename(char *out,size_t cap,const unsigned char *p,size_t n) {
    size_t k=0;for(size_t i=0;i<n&&k+1<cap;i++) {
        unsigned char c=p[i];out[k++]=((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.')?(char)c:'_';
    }
    out[k]=0;if(!strcmp(out,".")||!strcmp(out,"..")||!out[0]) strcpy(out,"file");
}
// Обработка кадров, полученных от сервера.
static void received(char type,const unsigned char *p,uint32_t n,Transfer *transfers) {
    if(type=='J'||type=='L') {
        char name[NAME_SIZE];size_t z=n<NAME_SIZE-1?n:NAME_SIZE-1;memcpy(name,p,z);name[z]=0;
        show(type=='J'?"[+]":"[-]",name,type=='J'?"joined the chat":"left the chat");return;
    }
    if(n<NAME_SIZE)return;
    char name[NAME_SIZE];memcpy(name,p,NAME_SIZE);name[NAME_SIZE-1]=0;
    const unsigned char *data=p+NAME_SIZE;size_t len=n-NAME_SIZE;
    if(type=='T') {putchar('\n');stamp();printf("%s: %.*s\n",name,(int)len,(const char*)data);fflush(stdout);return;}
    int slot=-1,free_slot=-1;
    for(int i=0;i<MAX_TRANSFERS;i++) {
        if(transfers[i].file&&strcmp(transfers[i].name,name)==0)slot=i;
        if(!transfers[i].file&&free_slot<0)free_slot=i;
    }
    // Начало приёма файла: создаём новый файл без перезаписи.
    if(type=='B') {
        if(slot>=0) {fclose(transfers[slot].file);transfers[slot].file=NULL;}
        if(free_slot<0&&slot<0)return;
        slot=slot>=0?slot:free_slot;
        char filename[128];safe_filename(filename,sizeof(filename),data,len);
        char path[256];int fd=-1;
        for(int attempt=0;attempt<100;attempt++) {
            snprintf(path,sizeof(path),"downloads/%s_%d_%s",name,attempt,filename);
            fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);
            if(fd>=0)break;
            if(errno!=EEXIST)break;
        }
        if(fd<0) {perror("save file");return;}
        transfers[slot].file=fdopen(fd,"wb");if(!transfers[slot].file){close(fd);return;}
        snprintf(transfers[slot].name,sizeof(transfers[slot].name),"%s",name);
        snprintf(transfers[slot].path,sizeof(transfers[slot].path),"%s",path);
        show("[FILE]",name,"started sending a file");
    // Записываем очередной блок файла.
    } else if(type=='C') {
        if(slot>=0&&len&&fwrite(data,1,len,transfers[slot].file)!=len) {perror("write file");fclose(transfers[slot].file);transfers[slot].file=NULL;}
    // Завершаем приём файла.
    } else if(type=='E'&&slot>=0) {
        fclose(transfers[slot].file);transfers[slot].file=NULL;
        show("[FILE]",name,transfers[slot].path);
    }
}
int main(int argc,char **argv) {
    if(argc<3||argc>4||!valid_name(argv[1])) {fprintf(stderr,"Usage: %s NICK SERVER_IP [PORT]\n",argv[0]);return 1;}
    int port=PORT;if(argc==4){char *e;long v=strtol(argv[3],&e,10);if(*e||v<1024||v>65535)return 1;port=(int)v;}
    signal(SIGINT,stop_client);signal(SIGTERM,stop_client);signal(SIGPIPE,SIG_IGN);
    // Создание TCP-сокета и подключение к серверу.
    int fd=socket(AF_INET,SOCK_STREAM,0);if(fd<0){perror("socket");return 1;}
    struct sockaddr_in addr={0};addr.sin_family=AF_INET;addr.sin_port=htons((uint16_t)port);
    if(inet_pton(AF_INET,argv[2],&addr.sin_addr)!=1){fprintf(stderr,"Invalid server IPv4\n");close(fd);return 1;}
    if(connect(fd,(struct sockaddr*)&addr,sizeof(addr))<0){perror("connect");close(fd);return 1;}
    int flags=fcntl(fd,F_GETFL,0);fcntl(fd,F_SETFL,flags|O_NONBLOCK);
    if(mkdir("downloads",0700)<0&&errno!=EEXIST){perror("mkdir downloads");close(fd);return 1;}
    InBuf in={0};OutBuf out={0};Transfer transfers[MAX_TRANSFERS]={0};
    // Помещаем уведомление о входе в очередь отправки.
    enqueue(&out,'J',argv[1],(uint32_t)strlen(argv[1]));
    FILE *upload=NULL;char upload_name[128]={0};int upload_end=0;
    printf("========== TCP GROUP CHAT ==========\nNickname: %s | Server: %s:%d\n",argv[1],argv[2],port);
    puts("Type text, /file PATH to send a file, /exit to leave.\n====================================");fflush(stdout);
    int connected=1,leaving=0;
    while(connected&&(running||!leaving||out.len)) {
        if(!running&&!leaving) {leaving=1;enqueue(&out,'L',NULL,0);}
        // Читаем отправляемый файл небольшими блоками.
        if(upload&&out.len<65536) {
            unsigned char chunk[CHUNK];size_t n=fread(chunk,1,sizeof(chunk),upload);
            if(n)enqueue(&out,'C',chunk,(uint32_t)n);
            if(n<sizeof(chunk)) {
                if(ferror(upload))perror("read upload");
                fclose(upload);upload=NULL;upload_end=1;
            }
        }
        if(upload_end&&out.len<65536) {enqueue(&out,'E',NULL,0);upload_end=0;show("[FILE]","You:","upload queued");}
        // Ожидаем события сокета и стандартного ввода.
        struct pollfd fds[2]={{.fd=fd,.events=POLLIN|(out.len?POLLOUT:0)},{.fd=STDIN_FILENO,.events=(!leaving&&!upload&&!upload_end?POLLIN:0)}};
        int r=poll(fds,2,250);
        if(r<0){if(errno==EINTR)continue;perror("poll");break;}
        if(fds[0].revents&(POLLERR|POLLHUP|POLLNVAL)) {connected=0;break;}
        // Принимаем данные и разбираем полные кадры.
        if(fds[0].revents&POLLIN) {
            ssize_t n=recv(fd,in.data+in.len,IN_CAP-in.len,0);
            if(n==0){connected=0;break;}
            if(n<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR){perror("recv");break;}
            if(n>0){
                in.len+=(size_t)n;char type;unsigned char payload[MAX_PAYLOAD];uint32_t z;int status=0;
                while((status=next_frame(&in,&type,payload,&z))>0)received(type,payload,z,transfers);
                if(status<0||in.len==IN_CAP){fprintf(stderr,"Invalid server frame\n");break;}
            }
        }
        // Отправляем данные из выходного буфера.
        if((fds[0].revents&POLLOUT)&&out.len) {
            ssize_t n=send(fd,out.data,out.len,MSG_NOSIGNAL);
            if(n>0){memmove(out.data,out.data+n,out.len-(size_t)n);out.len-=(size_t)n;}
            else if(n<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR){perror("send");break;}
        }
        // Обрабатываем текст и команды пользователя.
        if((fds[1].revents&POLLIN)&&!leaving) {
            char line[4096];if(!fgets(line,sizeof(line),stdin)){leaving=1;enqueue(&out,'L',NULL,0);continue;}
            line[strcspn(line,"\n")]=0;size_t n=strlen(line);
            if(!strcmp(line,"/exit")){leaving=1;enqueue(&out,'L',NULL,0);}
            else if(!strncmp(line,"/file ",6)) {
                const char *path=line+6;const char *base=strrchr(path,'/');base=base?base+1:path;
                if(!*base||strlen(base)>120){puts("Invalid filename");continue;}
                upload=fopen(path,"rb");if(!upload){perror("open file");continue;}
                safe_filename(upload_name,sizeof(upload_name),(const unsigned char*)base,strlen(base));
                if(enqueue(&out,'B',upload_name,(uint32_t)strlen(upload_name))<0){puts("Send queue full");fclose(upload);upload=NULL;}
                else show("[FILE]","You:","sending file...");
            } else if(n) {
                if(n>MAX_PAYLOAD-NAME_SIZE){puts("Message too long");continue;}
                if(enqueue(&out,'T',line,(uint32_t)n)<0)puts("Send queue full");
                else {putchar('\n');stamp();printf("You: %s\n",line);fflush(stdout);}
            }
        }
        if(leaving&&!out.len)break;
    }
    // Закрываем файлы и сетевое соединение.
    if(upload)fclose(upload);
    for(int i=0;i<MAX_TRANSFERS;i++)if(transfers[i].file)fclose(transfers[i].file);
    close(fd);puts("Disconnected.");return 0;
}
