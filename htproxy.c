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
#define CACHE_SIZE 10
#define RESPONSE_SIZE 100*1024
#define REQUEEST_MAX 2000

typedef struct {
  char request[REQUEEST_MAX];
  int req_len;
  char response[RESPONSE_SIZE];
  int resp_len;
  
  long count;
} entry_t;

int create_listening_socket(char* port);
int create_client_socket(char* host, char* port);
int find_lastline_index(char request[], int len);
void read_header(int sockfd, char buf[], int *len, int max_len);
void print_tail(char request[], int len);
int extract_host(char request[], char host[]);
void extract_uri(char *request, char *uri);
long extract_content_length(char *header);
void relay_response(int server_fd, int client_fd, long content_len);
void clean_host(char *host);
int can_cache(entry_t cache[], char request[], int request_len, long *count);
int is_full(entry_t cache[]);
int find_empty_or_lru(entry_t cache[]);
int main(int argc, char** argv) {
    char* port = argv[2];
    int listening_sockfd = create_listening_socket(port);
    entry_t cache[CACHE_SIZE];
    long use_counter = 0;

    for (int i = 0; i < CACHE_SIZE; i++) {
        cache[i].count = 0;
        cache[i].req_len = 0;
        cache[i].resp_len = 0;
    }

    while (1) {
        struct sockaddr_storage client_addr;
        socklen_t addr_size = sizeof(client_addr);
        int sockfd = accept(listening_sockfd, (struct sockaddr *)&client_addr, &addr_size);
        printf("Accepted\r\n");
        fflush(stdout);

        char request_buffer[MAX_HEADER_SIZE];
        int request_len = 0;
        read_header(sockfd, request_buffer, &request_len, sizeof(request_buffer));
        print_tail(request_buffer, request_len);

        char host[HOST_LEN];
        extract_host(request_buffer, host);
        clean_host(host);

        char uri[HOST_LEN];
        extract_uri(request_buffer, uri);

        if (argc == 4 && request_len < REQUEEST_MAX) {
            int hit = can_cache(cache, request_buffer, request_len, &use_counter);
            if (hit >= 0) {
                printf("Serving %s %s from cache\r\n", host, uri);
                fflush(stdout);
                write(sockfd, cache[hit].response, cache[hit].resp_len);
                close(sockfd);
                continue;
            }

            int empty_index = -1;
            for (int i = 0; i < CACHE_SIZE; i++) {
                if (cache[i].req_len == 0) {
                    empty_index = i;
                    break;
                }
            }

            int evict_index = -1;
            if (empty_index == -1) {
                evict_index = 0;
                long lru = cache[0].count;
                for (int i = 1; i < CACHE_SIZE; i++) {
                    if (cache[i].count < lru) {
                        evict_index = i;
                        lru = cache[i].count;
                    }
                }
                char tmp_uri[HOST_LEN];
                extract_uri(cache[evict_index].request, tmp_uri);
                char tmp_host[HOST_LEN];
                extract_host(cache[evict_index].request, tmp_host);
                clean_host(tmp_host);
                printf("Evicting %s %s from cache\r\n", tmp_host, tmp_uri);
                fflush(stdout);
            }

            printf("GETting %s %s\r\n", host, uri);
            fflush(stdout);

            int server_sockfd = create_client_socket(host, SERVER_PORT);
            write(server_sockfd, request_buffer, request_len);

            char response_hdr[MAX_HEADER_SIZE];
            int hdr_len = 0;
            read_header(server_sockfd, response_hdr, &hdr_len, sizeof(response_hdr));
            write(sockfd, response_hdr, hdr_len);

            long content_len = extract_content_length(response_hdr);
            printf("Response body length %ld\r\n", content_len);
            fflush(stdout);

            int cache_index = (empty_index != -1) ? empty_index : evict_index;

            if (cache_index != -1 && content_len < RESPONSE_SIZE) {
                memcpy(cache[cache_index].request, request_buffer, request_len);
                cache[cache_index].req_len = request_len;
                memcpy(cache[cache_index].response, response_hdr, hdr_len);
                int total_len = hdr_len;
                long remaining = content_len;

                while (remaining > 0 && total_len < RESPONSE_SIZE) {
                    ssize_t n = read(server_sockfd, cache[cache_index].response + total_len, RESPONSE_SIZE - total_len);
                    if (n <= 0) break;
                    write(sockfd, cache[cache_index].response + total_len, n);
                    total_len += n;
                    remaining -= n;
                }

                cache[cache_index].resp_len = total_len;
                cache[cache_index].count = ++use_counter;
            } else {
                relay_response(server_sockfd, sockfd, content_len);
            }

            close(server_sockfd);
            close(sockfd);
            continue;
        }

        // Fallback: not caching
        printf("GETting %s %s\r\n", host, uri);
        fflush(stdout);

        int server_sockfd = create_client_socket(host, SERVER_PORT);
        write(server_sockfd, request_buffer, request_len);

        char response_hdr[MAX_HEADER_SIZE];
        int hdr_len = 0;
        read_header(server_sockfd, response_hdr, &hdr_len, sizeof(response_hdr));
        write(sockfd, response_hdr, hdr_len);

        long content_len = extract_content_length(response_hdr);
        printf("Response body length %ld\r\n", content_len);
        fflush(stdout);
        relay_response(server_sockfd, sockfd, content_len);
        close(server_sockfd);
        close(sockfd);
    }

    return 0;
}


//A helper function that examines the cache. 
int can_cache(entry_t cache[], char request[], int request_len, long *count) {
   for(int i = 0; i < CACHE_SIZE; i++) {
      //Hit
      if(cache[i].req_len == request_len && memcmp(request, cache[i].request, request_len) == 0) {
         cache[i].count = ++(*count);
         return i;
      }
   }
   //Miss
   return -1;
}

int find_empty_or_lru(entry_t cache[]) {
   int index = -1;
   long lru = cache[0].count;
   for (int i = 0; i < CACHE_SIZE; i++) {
      if(cache[i].req_len == 0){
         return i;
      }
      if(cache[i].count <= lru) {
         index = i;
         lru = cache[i].count;
      }
   }
   return index;
}

int is_full(entry_t cache[]) {
   for(int i = 0; i < CACHE_SIZE; i++) {
      if(cache[i].req_len == 0) {
         return 0;
      }
   }
   return 1;
}

//Read the header from client
void read_header(int sockfd, char buf[], int *len, int max_len) {
   char c;
   *len = 0;
   while (read(sockfd, &c, sizeof(c)) == 1) {
      if (*len >= max_len - 1) {
         fprintf(stderr, "Request too large\n");
         break;
     }
      buf[*len] = c;
      (*len)++;
      if (*len >= 4 &&
         buf[*len - 1] == '\n' &&
         buf[*len - 2] == '\r' &&
         buf[*len - 3] == '\n' &&
         buf[*len - 4] == '\r') {
         break;
      }
   }
   buf[*len] = '\0'; 
}

//Print tail information from header
void print_tail(char request[], int len) {
    int lastline_idx = find_lastline_index(request, len);
    printf("Request tail ");
    fflush(stdout);
    for (int i = lastline_idx; i < len - 4; i++) {
        printf("%c", request[i]);
        fflush(stdout);
    }
    printf("\r\n");
    fflush(stdout);
}

int find_lastline_index(char request[], int len) {
   for(int i = len - 4; i > 0; i--) {
      if(request[i] == '\n' && request[i-1] == '\r') {
         return i+1;
      }
   }
   return -1;
}

void clean_host(char *host) {
   size_t len = strlen(host);
   if (len >= 2 && host[0] == '[' && host[len - 1] == ']') {
      for (size_t i = 1; i < len - 1; i++) {
         host[i - 1] = host[i];
      }
      host[len - 2] = '\0';
   }
}

//extract the host information from header
int extract_host(char request[], char host[]) {
    char *end_of_headers = strstr(request, "\r\n\r\n");
    char *line = request;

    while (line < end_of_headers) {
        char *next_line = strstr(line, "\r\n");
        if (!next_line) { 
         break;
        }
        size_t linelen = next_line - line;
        if (linelen >= 6 && strncasecmp(line, "Host: ", 6) == 0) {
            char *val = line + 6;
            size_t copy_len = next_line - val;
            memcpy(host, val, copy_len);
            host[copy_len] = '\0';
            return 1;
        }
        line = next_line + 2;
    }
    return 0;
}

//Extract uri information from header
void extract_uri(char *request, char *uri) {
   char *start = strchr(request, ' ');
   start++;
   char *end = strchr(start, ' ');
   size_t len = end - start;
   memcpy(uri, start, len);
   uri[len] = '\0';
}

long extract_content_length(char *header) {
   char *end_of_headers = strstr(header, "\r\n\r\n");
   if (end_of_headers == NULL) {
      fprintf(stderr, "Malformed response\n");
      exit(EXIT_FAILURE);
   }
   char *line = header;
   while (line < end_of_headers) {
      char *next = strstr(line, "\r\n");
      if (!next) {
         break;
      }
      size_t len = next - line;
      if (len >= 16 && strncasecmp(line, "Content-Length: ", 16) == 0) {
         char *val = line + 16;
         return strtol(val, NULL, 10);
        }

      line = next + 2;
   }
   return -1; 
}

void relay_response(int server_fd, int client_fd, long content_len) {
    char buf[4096];
    long remaining = content_len;

    while (remaining > 0) {
      ssize_t to_read;
      if (remaining < (long)sizeof(buf)) {
         to_read = remaining;
      } else {
         to_read = sizeof(buf);
      }
      ssize_t n = read(server_fd, buf, to_read);
      if (n <= 0) {
         perror("read body");
         break;
      }
      write(client_fd, buf, n);
      remaining -= n;
   }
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
      freeaddrinfo(res);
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
   hints.ai_flags = 0;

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
      fprintf(stderr, "Failed to connect here\n");
      exit(EXIT_FAILURE);
   }
   freeaddrinfo(servinfo);
   return sockfd;
 }