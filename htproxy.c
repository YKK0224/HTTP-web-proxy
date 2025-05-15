#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <netdb.h>         
#include <sys/socket.h>     
#include <netinet/in.h>
#define BACKLOG 10
#define HOST_LEN 255
#define SERVER_PORT "80"
#define MAX_HEADER_SIZE 8192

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
      char *line = request_buffer;
      char *end_of_headers = strstr(request_buffer, "\r\n\r\n");
      while(line < end_of_headers) {
         char *next_line = strstr(line, "\r\n");
         if (!next_line) {
            break;
         }
         size_t linelen = next_line - line;

         if (linelen >= 5 && strncasecmp(line, "Host:", 5) == 0) {
            char *val = line + 5;
            while (*val == ' ' && val < next_line){
               val++;
            }
            size_t copy_len = next_line - val;
            memcpy(host, val, copy_len);
            host[copy_len] = '\0';
            break;
         }
         line = next_line + 2;
      }

      char host_clean[HOST_LEN];
      char* host_ptr = host;
      size_t h_len = strlen(host);

      if (h_len >= 2 && host[0] == '[' && host[h_len-1] == ']') {
         size_t inner = h_len - 1;
         if(inner >= h_len) {
            inner = h_len - 1;
         }
         memcpy(host_clean, host + 1, inner);
         host_clean[inner] = '\0';
         host_ptr = host_clean;
      }

      int server_sockfd = create_client_socket(host_ptr, SERVER_PORT);
      write(server_sockfd, request_buffer, request_len);

      long body_len = 0;
      char *req_hdr_end = strstr(request_buffer, "\r\n\r\n");
      if (req_hdr_end) {
         char *p = request_buffer;
         while (p < req_hdr_end) {
            char *eol = strstr(p, "\r\n");
            if (!eol) break;
            if ((size_t)(eol - p) >= 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
               char *val = p + 15;
               while (val < eol && (*val == ' ' || *val == '\t')) val++;
               body_len = strtol(val, NULL, 10);
               break;
         }
         p = eol + 2;
         }
      }

      if (body_len > 0) {
         char buf[4096];
         long remaining = body_len;
         while (remaining > 0) {
            ssize_t m = read(sockfd, buf, remaining < sizeof(buf) ? remaining : sizeof(buf));
            if (m <= 0) {
               perror("read request body");
               break;
            }
         write(server_sockfd, buf, m);
         remaining -= m;
         }
      }
      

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
            break;
         }
         uri[uri_len] = '\0';
      }
      printf("GETting %s %s\r\n", host, uri);
      fflush(stdout);

      char header[MAX_HEADER_SIZE];
      int header_len = 0;
      ssize_t n;
      while(header_len < MAX_HEADER_SIZE - 1){
         n = read(server_sockfd, &c, 1);
         if (n <= 0) {
            perror("read headers");
            exit(EXIT_FAILURE);
         }
         header[header_len++] = c;
         if(header_len >= 4 && header[header_len - 1] == '\n'
            && header[header_len - 2] == '\r'
            && header[header_len - 3] == '\n'
            && header[header_len - 4] == '\r') {
               break;
         }
      }
      header[header_len] = '\0';
      end_of_headers = strstr(header, "\r\n\r\n");
      if (end_of_headers == NULL) {
         fprintf(stderr, "Malformed response\n");
         exit(EXIT_FAILURE);
      }

      long content_len = 0;
      line = header;
      while(line < end_of_headers) {
         char *nxt = strstr(line, "\r\n");
         if(nxt == NULL) {
            break;
         }
         size_t linelen = nxt - line;
         if(linelen >= 16 && strncasecmp(line, "Content-Length: ", 16) == 0) {
            char *val = line + 16;
            content_len = strtol(val, NULL, 10);
            break;
         }
         line = nxt + 2;
      }
      if (content_len < 0) {
         fprintf(stderr, "No Content-Length header\n");
      } else {
         printf("Response body length %ld\r\n", content_len);
         fflush(stdout);
      }
      write(sockfd, header, header_len);
      char buf[4096];
      long remaining = content_len;
      while (remaining > 0) {
         ssize_t to_read;
         if (remaining < (long)sizeof(buf)) {
            to_read = remaining;
         } else {
            to_read = sizeof(buf);
         }

         n = read(server_sockfd, buf, to_read);
         if (n <= 0) {
            perror("read body");
            break;
         }
         write(sockfd, buf, n);
         remaining -= n;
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