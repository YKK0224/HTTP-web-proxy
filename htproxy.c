#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <netdb.h>         
#include <sys/socket.h>     
#include <netinet/in.h>
#define BACKLOG 10
#define HOST_LEN 128
#define SERVER_PORT "80"
#define MAX_BUFFER_SIZE 8192

int create_listening_socket(char* port);
int create_client_socket(char* host, char* port);
int find_lastline_index(char request[], int len);

int main(int argc, char** argv) {
   char* port = argv[2];
   int listening_sockfd = create_listening_socket(port);

   while(1) {
      struct sockaddr_storage client_addr;
      socklen_t addr_size = sizeof(client_addr);
      int sockfd = accept(listening_sockfd, (struct sockaddr *)&client_addr, &addr_size);
      printf("Accepted\r\n");
      fflush(stdout);

      char request_buffer[1024];
      int request_len = 0;
      char c;
      //Read the request
      while(read(sockfd, &c, sizeof(c))) {
         request_buffer[request_len] = c;
         request_len++;
         //这个size可能有问题需要修改
         if (request_len >= sizeof(request_buffer) - 1) {
            fprintf(stderr, "Request too large\n");
            break;
          }
         if(request_len >= 4 && request_buffer[request_len - 1] == '\n' 
            && request_buffer[request_len - 2] == '\r' 
            && request_buffer[request_len - 3] == '\n' 
            && request_buffer[request_len - 4] == '\r' ) {
               break;
               }
      }

      //Print the request tail
      int lastline_idx = find_lastline_index(request_buffer, request_len);
      printf("Request tail ");
      fflush(stdout);
      for(int i = lastline_idx; i < request_len - 4; i++) {
         printf("%c", request_buffer[i]);
         fflush(stdout);
      }
      printf("\r\n");
      fflush(stdout);

      request_buffer[request_len] = '\0';
      char host[HOST_LEN];
      char* line = request_buffer;
      char* end_of_headers = strstr(request_buffer, "\r\n\r\n");
      while(line < end_of_headers) {
         char* next_line = strstr(line, "\r\n");
         if (!next_line) {
            break;
         }
         size_t linelen = next_line - line;

         if (linelen >= 5 && strncasecmp(line, "Host:", 5) == 0) {
            char* val = line + 5;
            while (*val == ' ' && val < next_line){
               val++;
            }
            size_t copylen = next_line - val;
            memcpy(host, val, copylen);
            host[copylen] = '\0';
            break;
         }
         line = next_line + 2;
      }

      int server_sockfd = create_client_socket(host, SERVER_PORT);
      write(server_sockfd, request_buffer, request_len);
      int uri_index = 0;
      char uri[HOST_LEN];
      int uri_len = 0;
      for(int i = 0; i < request_len; i++) {
         if(request_buffer[i] == ' ') {
            uri_index = i + 1;
            break;
         }
      }
      for(int i = uri_index; i < request_len; i++) {
         if(request_buffer[i] != ' ') {
            uri[uri_len] = request_buffer[i];
            uri_len++;
         } else {
            uri[uri_len] = '\0';
            break;
         }
      }
      printf("GETing %s %s\r\n", host, uri);
      fflush(stdout);

      char response_buffeer[MAX_BUFFER_SIZE];
      int response_len = 0;
      char content_len[HOST_LEN];
      while(read(server_sockfd, &c, sizeof(c))) {
         write(sockfd, &c, sizeof(c));
         response_buffeer[response_len] = c;
         response_len++;
         response_buffeer[response_len] = '\0';
         if(response_len >= 2 && response_buffeer[response_len - 1] == '\n'
         && response_buffeer[response_len - 2] == '\r') {
            if(strncasecmp(response_buffeer, "Content-Length: ", 16) == 0) {
               for(int i = 16;response_buffeer[i] != '\r';i++) {
                  content_len[i] = response_buffeer[i];
                  content_len[i+1] = '\0';
               }
            }
            response_len = 0;
            memset(response_buffeer, '\0', sizeof(response_buffeer));
            }
      }

   }
    return 0;
}






int find_lastline_index(char request[], int len) {
   for(int i = len - 4; i > 0; i--) {
      if(request[i] == '\n' && request[i-1] == '\r') {
         return i+1;
      }
   }
   return -1;
}



int create_listening_socket(char* port) {
   int sockfd, re = 1, s;
   struct addrinfo hints, *res, *rp;

   memset(&hints, 0, sizeof hints);
   hints.ai_family = AF_UNSPEC;
   hints.ai_socktype = SOCK_STREAM;
   hints.ai_flags = AI_PASSIVE;

   s = getaddrinfo(NULL, port, &hints, &res);
   if (s != 0) {
      fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(s));
      exit(EXIT_FAILURE);
  }

   for(rp = res; rp != NULL; rp = rp->ai_next) {
      sockfd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);

      if(setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &re, sizeof(int)) < 0) {
         perror("setsockopt");
         exit(EXIT_FAILURE);
      }

      if(bind(sockfd, rp->ai_addr, rp->ai_addrlen) == 0) {
         break;
      }

      close(sockfd);

   }

   if (rp == NULL) {
      fprintf(stderr, "Failed to bind socket\n");
      exit(EXIT_FAILURE);
   }
   freeaddrinfo(res);

   if(listen(sockfd, BACKLOG) < 0) {
      perror("listen");
      exit(EXIT_FAILURE);
   }
   return sockfd;
 }


int create_client_socket(char* host, char* port) {
   int sockfd, s;
   struct addrinfo hints, *servinfo, *rp;

   memset(&hints, 0, sizeof hints);
   hints.ai_family = AF_UNSPEC;
   hints.ai_socktype = SOCK_STREAM;

   s = getaddrinfo(host, port, &hints, &servinfo);
   if (s != 0) {
      fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(s));
      exit(EXIT_FAILURE);
   }

   for(rp = servinfo; rp != NULL; rp = rp->ai_next) {
      sockfd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
      if(sockfd == -1) {
         continue;
      }

      if(connect(sockfd, rp->ai_addr, rp->ai_addrlen) != -1) {
         break;
      }

      close(sockfd);
   }

   if(rp == NULL) {
      freeaddrinfo(servinfo);
      fprintf(stderr, "Failed to connect\n");
      exit(EXIT_FAILURE);
   }
   freeaddrinfo(servinfo);
   return sockfd;
 }