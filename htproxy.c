#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <netdb.h>         
#include <sys/socket.h>     
#include <netinet/in.h>
#include <time.h>

#define BACKLOG 10
#define HOST_LEN 255
#define SERVER_PORT "80"
#define MAX_HEADER_SIZE 8192
#define CACHE_SIZE 10
#define RESPONSE_SIZE 100*1024
#define REQUEEST_MAX 2000
#define BODY_LEN 4096

typedef struct {
  char request[REQUEEST_MAX];
  int req_len;
  char response[RESPONSE_SIZE];
  int resp_len;
  
  long count;

  char   host[HOST_LEN+1];
  char   uri[HOST_LEN+1];
  time_t timestamp;  //time when it got into the cache
  int    max_age;    //From cache-control
  int    valid; 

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
void cache_hit(entry_t cache[], char host[], char uri[], int sockfd, int index);
void evict_cache(entry_t cache[], int index);
void copy_to_cache(entry_t *entry, int client_fd, int server_fd, 
                  char *request_buf, int request_len, 
                  char *resp_hdr, int hdr_len, long content_len, 
                  long *use_counter, char *host, char *uri);
int valid_caching(char *hdr, char *host, char *uri);
int extract_cache_control(char *header, char *control);

int main(int argc, char** argv) {
   if (argc < 3) {
        fprintf(stderr, "Usage: %s -p port [-c]\n", argv[0]);
        exit(EXIT_FAILURE);
    }
   //Read the port number from command line and create a listening socket
   char* port = argv[2];
   int listening_sockfd = create_listening_socket(port);
   //Create and initialise a cache for requests
   entry_t cache[CACHE_SIZE];
   long use_counter = 0;
   for(int i = 0; i < CACHE_SIZE; i++) {
      cache[i].count     = 0;
      cache[i].req_len   = 0;
      cache[i].resp_len  = 0;
      cache[i].valid     = 0;
      cache[i].max_age   = -1;
      cache[i].timestamp = 0;
      cache[i].host[0]   = '\0';
      cache[i].uri[0]    = '\0';
   }

   while(1) {
      //Accept request
      struct sockaddr_storage client_addr;
      socklen_t addr_size = sizeof(client_addr);
      int sockfd = accept(listening_sockfd, (struct sockaddr *)&client_addr, &addr_size);
      if (sockfd < 0) {
         perror("accept");
         continue;
      }
      printf("Accepted\r\n");
      fflush(stdout);

      char request_buffer[MAX_HEADER_SIZE];
      int request_len = 0;
      //Read the request
      read_header(sockfd, request_buffer, &request_len, sizeof(request_buffer));
      //Print the request tail
      print_tail(request_buffer, request_len);
      //Extracts host and uri from request header
      char host[HOST_LEN + 1];
      extract_host(request_buffer, host);
      char uri[HOST_LEN + 1];
      extract_uri(request_buffer, uri);

      //If cacheable
      if(argc == 4 && request_len < REQUEEST_MAX) {
         //Stale detection 
         for (int i = 0; i < CACHE_SIZE; i++) {
            if(cache[i].valid && strcmp(cache[i].host,host) == 0 && strcmp(cache[i].uri,uri) == 0){
               time_t now = time(NULL);
               if(cache[i].max_age >= 0 && now - cache[i].timestamp > cache[i].max_age){
                  printf("Stale entry for %s %s\n",cache[i].host,cache[i].uri);
                  fflush(stdout);
                  cache[i].valid = 0;
                  break;
               }

            //Serve from cache
            printf("Serving %s %s from cache\n", cache[i].host, cache[i].uri);
            fflush(stdout);
            write(sockfd, cache[i].response, cache[i].resp_len);
            close(sockfd);
            goto next_request;

            }
         }

         /*
         int hit = can_cache(cache, request_buffer, request_len, &use_counter);
         //Haldle cache hit
         if(hit >= 0) {
            cache_hit(cache, host, uri, sockfd, hit);
            continue;
         }
         */

         //Evict the least recent used entry if cache is full
         int store_index = find_empty_or_lru(cache);
         if(is_full(cache)) {
            evict_cache(cache, store_index);
         }

         printf("GETting %s %s\r\n", host, uri);
         fflush(stdout);

         //Create the socet to connect to server and acquire response
         int server_sockfd = create_client_socket(host, SERVER_PORT);
         write(server_sockfd, request_buffer, request_len);

         //Extracts the response header, and write to client
         char response_hdr[MAX_HEADER_SIZE];
         int hdr_len = 0;
         read_header(server_sockfd, response_hdr, &hdr_len, sizeof(response_hdr));
         write(sockfd, response_hdr, hdr_len);
         //Extract content length
         long content_len = extract_content_length(response_hdr);
         printf("Response body length %ld\r\n", content_len);
         fflush(stdout);
         //Cache the response if eligible
         copy_to_cache(&cache[store_index], sockfd, server_sockfd, request_buffer, request_len, 
                        response_hdr, hdr_len, content_len, &use_counter, host, uri);

         close(server_sockfd);
         close(sockfd);
         continue;
      }
      //If cache is not required, directly relay the response to client
      printf("GETting %s %s\r\n", host, uri);
      fflush(stdout);

      int server_sockfd = create_client_socket(host, SERVER_PORT);
      write(server_sockfd, request_buffer, request_len);

      char response_hdr[MAX_HEADER_SIZE + 1];
      int hdr_len = 0;
      read_header(server_sockfd, response_hdr, &hdr_len, sizeof(response_hdr));
      write(sockfd, response_hdr, hdr_len);

      long content_len = extract_content_length(response_hdr);
      printf("Response body length %ld\r\n", content_len);
      fflush(stdout);
      relay_response(server_sockfd, sockfd, content_len);
      close(server_sockfd);
      close(sockfd);
   
   next_request:
         ;
   }
   return 0;
}


/*
//A helper function that examines the cache. Return 1 if there is a hit, -1 if miss. 
int can_cache(entry_t cache[], char request[], int request_len, long *count) {
   for(int i = 0; i < CACHE_SIZE; i++) {
      //Hit, update the count 
      if(cache[i].req_len == request_len && memcmp(request, cache[i].request, request_len) == 0) {
         cache[i].count = ++(*count);
         return i;
      }
   }
   //Miss
   return -1;
}
//A helper function that handles cache hit
void cache_hit(entry_t cache[], char host[], char uri[], int sockfd, int index) {
   printf("Serving %s %s from cache\r\n", host, uri);
   fflush(stdout);
   //Directly write to client by using cache, without connecting to actual server
   write(sockfd, cache[index].response, cache[index].resp_len);
   close(sockfd);
}

//A helper function that evicts a least recent used entry
void evict_cache(entry_t cache[], int index) {
   char tmp_uri[HOST_LEN];
   extract_uri(cache[index].request, tmp_uri);

   char tmp_host[HOST_LEN];
   extract_host(cache[index].request, tmp_host);
   //Print eviction information
   printf("Evicting %s %s from cache\r\n", tmp_host, tmp_uri);
   fflush(stdout);
   //Clean the entry
   cache[index].req_len = 0;
   cache[index].resp_len = 0;
   cache[index].count = 0;
   memset(cache[index].request, 0, sizeof(cache[index].request));
   memset(cache[index].response, 0, sizeof(cache[index].response));

   //Mark it as not working it it has been kicked out 
   cache[index].valid = 0;
}

//A helper function that copy the request and response to cache
void copy_to_cache(entry_t *entry, int client_fd, int server_fd, char *request_buf, int request_len, 
   char *resp_hdr, int hdr_len, long content_len, long *use_counter, char *host, char *uri) {

   if(valid_caching(resp_hdr, host, uri) && request_len < REQUEEST_MAX && content_len <= RESPONSE_SIZE - hdr_len) {
     
      //Saving host and uri
      memcpy(entry->host, host, strlen(host) + 1);
      memcpy(entry->uri , uri , strlen(uri ) + 1);

      //Saving the timestamp
      entry->timestamp = time(NULL);

      //Make the max_age as -1
      entry->max_age   = -1;
      {
         char control[HOST_LEN + 1];
         if (extract_cache_control(resp_hdr, control)) {
            char *ma = strcasecmp(control, "max-age=");
            if (ma) entry->max_age = atoi(ma + strlen("max-age="));
         }
      }
     
      //Store the request and response
      memcpy(entry->request, request_buf, request_len);
      entry->req_len = request_len;
      memcpy(entry->response, resp_hdr, hdr_len);
      int total_len = hdr_len;


      //Read the following response body from server, and stores in cache
      long remaining = content_len;
      while (remaining > 0 && total_len < RESPONSE_SIZE) {
         ssize_t n = read(server_fd, entry->response + total_len, RESPONSE_SIZE - total_len);
         if (n <= 0) {
            break;
         }
         //Update the response to client
         write(client_fd, entry->response + total_len, n);
         total_len += n;
         remaining -= n;
        }
         //Update the count for finding lru
         entry->resp_len = total_len;
         entry->count = ++(*use_counter);

         //Make the cache as working 
         entry->valid = 1;
      } else {
         //Relay the response to client if cache restriction is not followed
         relay_response(server_fd, client_fd, content_len);
    }

}

//A function that determines whether current response can be cached
int valid_caching(char *hdr, char *host, char *uri) {
   //Extract cache control header
   char cache_control[HOST_LEN];
   int has_header = extract_cache_control(hdr, cache_control);
   //Can cache if doesn't have this header
   if(!has_header){
      return 1;
   }
   //Loop through the string in this header, divided by comma
   char *start = cache_control;
   while(start) {
      //Ignore the space
      if(*start == ' '){
         start++;
         continue;
      }
      char *comma = strchr(start, ',');
      size_t len ;
      if(comma) {
         len = comma - start;
      } else {
         len = strlen(start);
      }
      //Find key words, can't cache if found
      if((len == 7  && strncasecmp(start, "private", 7) == 0) ||
         (len == 8  && strncasecmp(start, "no-store", 8) == 0) ||
         (len == 8  && strncasecmp(start, "no-cache", 8) == 0) ||
         (len == 9  && strncasecmp(start, "max-age=0", 9) == 0) ||
         (len == 15  && strncasecmp(start, "must-revalidate", 15) == 0) ||
         (len == 16  && strncasecmp(start, "proxy-revalidate", 16) == 0)) {
         printf("Not caching %s %s\r\n", host, uri);
         fflush(stdout);
         return 0;
      }
      if(!comma) {
         break;
      }
      //Go to next sub string
      start = comma + 1;
   }
   //Can cache if no keyword found
   return 1;
}

//A helper function that finds an empty index, or the least recent used index from cache
int find_empty_or_lru(entry_t cache[]) {
   int index = -1;
   long lru = __LONG_MAX__;
   for (int i = 0; i < CACHE_SIZE; i++) {
      //Finding empth index
      if(cache[i].req_len == 0){
         return i;
      }
      //Finding least recent used index
      if(cache[i].count < lru) {
         index = i;
         lru = cache[i].count;
      }
   }
   return index;
}
//Function that examines whether a cache is full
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
      //Loop until \r\n\r\n, indicating the end of header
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
//Find the index of end of a line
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
   //Loop through each line until end of header
   while (line < end_of_headers) {
      char *next_line = strstr(line, "\r\n");
      if (!next_line) { 
         break;
      }
      size_t linelen = next_line - line;
      //Extract host information when found
      if (linelen >= 6 && strncasecmp(line, "Host: ", 6) == 0) {
         char *val = line + 6;
         size_t copy_len = next_line - val;
         memcpy(host, val, copy_len);
         host[copy_len] = '\0';
         return 1;
      }
      //Increment to next line
      line = next_line + 2;
   }
   return 0;
}
//Find cache control header, and store the string in this header to control
int extract_cache_control(char *header, char *control) {
   char *end_of_headers = strstr(header, "\r\n\r\n");
   char *line = header;
   while (line < end_of_headers) {
      char *next = strstr(line, "\r\n");
      if (!next) {
         break;
      }
      size_t linelen = next - line;
      if (linelen >= 15 && strncasecmp(line, "Cache-Control: ", 15) == 0) {
         char *val = line + 15;
         size_t copylen = next - val;
         memcpy(control, val, copylen);
         control[copylen] = '\0';
         return 1;
      }
      line = next + 2;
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

//Extracts the content length from response
long extract_content_length(char *header) {
   char *end_of_headers = strstr(header, "\r\n\r\n");
   char *line = header;
   //Same logic as extract host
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

//Relay the reponse after extracting the response header
void relay_response(int server_fd, int client_fd, long content_len) {
   //A buffer is used to read and write in big chunks, avoid overhead of switch
    char buf[BODY_LEN];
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

//Creates a listening socket
int create_listening_socket(char* port) {
   int sockfd, re = 1, s;
   struct addrinfo hints, *res, *rp;

   memset(&hints, 0, sizeof(hints));
   hints.ai_family = AF_INET6;
   hints.ai_socktype = SOCK_STREAM;
   hints.ai_flags = AI_PASSIVE;

   s = getaddrinfo(NULL, port, &hints, &res);
   if (s != 0) {
      exit(1);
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

//Create a client socket
int create_client_socket(char* host, char* port) {
   int sockfd, s;
   struct addrinfo hints, *servinfo, *rp;

   memset(&hints, 0, sizeof hints);
   hints.ai_family = AF_INET6;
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

 */

 int create_listening_socket(char* port) {
    int sockfd, opt = 1;
    struct addrinfo hints, *res, *rp;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    if (getaddrinfo(NULL, port, &hints, &res) != 0) exit(1);
    for (rp = res; rp; rp = rp->ai_next) {
        sockfd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (sockfd < 0) continue;
        setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        if (bind(sockfd, rp->ai_addr, rp->ai_addrlen) == 0) break;
        close(sockfd);
    }
    if (!rp) exit(1);
    freeaddrinfo(res);
    if (listen(sockfd, BACKLOG) < 0) exit(1);
    return sockfd;
}

int create_client_socket(char* host, char* port) {
    int sockfd;
    struct addrinfo hints, *res, *rp;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0) exit(1);
    for (rp = res; rp; rp = rp->ai_next) {
        sockfd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (sockfd < 0) continue;
        if (connect(sockfd, rp->ai_addr, rp->ai_addrlen) == 0) break;
        close(sockfd);
    }
    if (!rp) exit(1);
    freeaddrinfo(res);
    return sockfd;
}

void read_header(int sockfd, char buf[], int *len, int max_len) {
    *len = 0;
    char c;
    while (read(sockfd, &c, 1) == 1) {
        if (*len < max_len - 1) buf[(*len)++] = c;
        if (*len >= 4 && buf[*len-1]=='\n' && buf[*len-2]=='\r' && buf[*len-3]=='\n' && buf[*len-4]=='\r') break;
    }
    buf[*len] = '\0';
}

void print_tail(char request[], int len) {
    int idx = 0;
    for (int i = len-4; i > 0; i--) {
        if (request[i]=='\n' && request[i-1]=='\r') { idx = i+1; break; }
    }
    printf("Request tail "); fflush(stdout);
    fwrite(request+idx, 1, len-idx-2, stdout);
    printf("\n"); fflush(stdout);
}

int extract_host(char request[], char host[]) {
    char *eoh = strstr(request, "\r\n\r\n");
    for (char *p = request; p < eoh; p = strstr(p, "\r\n") + 2) {
        if (strncasecmp(p, "Host: ", 6) == 0) {
            p += 6;
            int l = strstr(p, "\r\n") - p;
            memcpy(host, p, l);
            host[l] = '\0';
            return 1;
        }
    }
    return 0;
}

void extract_uri(char *request, char *uri) {
    char *s = strchr(request, ' ') + 1;
    char *e = strchr(s, ' ');
    int l = e - s;
    memcpy(uri, s, l);
    uri[l] = '\0';
}

long extract_content_length(char *header) {
    char *eoh = strstr(header, "\r\n\r\n");
    for (char *p = header; p < eoh; p = strstr(p, "\r\n") + 2) {
        if (strncasecmp(p, "Content-Length: ", 16) == 0) {
            return atol(p + 16);
        }
    }
    return -1;
}

void relay_response(int server_fd, int client_fd, long content_len) {
    char buf[BODY_LEN];
    long rem = content_len;
    while (rem > 0) {
        int to_read = rem < sizeof(buf) ? rem : sizeof(buf);
        int n = read(server_fd, buf, to_read);
        if (n <= 0) break;
        write(client_fd, buf, n);
        rem -= n;
    }
}

int can_cache(entry_t cache[], char request[], int req_len, long *count) {
    for (int i = 0; i < CACHE_SIZE; i++) {
        if (cache[i].req_len == req_len && !memcmp(cache[i].request, request, req_len)) {
            cache[i].count = ++(*count);
            return i;
        }
    }
    return -1;
}

int is_full(entry_t cache[]) {
    for (int i = 0; i < CACHE_SIZE; i++) if (!cache[i].valid) return 0;
    return 1;
}

int find_empty_or_lru(entry_t cache[]) {
    int idx = 0;
    long lm = cache[0].count;
    for (int i = 1; i < CACHE_SIZE; i++) {
        if (!cache[i].valid) return i;
        if (cache[i].count < lm) { lm = cache[i].count; idx = i; }
    }
    return idx;
}

void cache_hit(entry_t cache[], char host[], char uri[], int sockfd, int index) {
    printf("Serving %s %s from cache\n", host, uri); fflush(stdout);
    write(sockfd, cache[index].response, cache[index].resp_len);
    close(sockfd);
}

void evict_cache(entry_t cache[], int index) {
    printf("Evicting %s %s from cache\n", cache[index].host, cache[index].uri); fflush(stdout);
    cache[index].valid = 0;
}

void copy_to_cache(entry_t *entry, int client_fd, int server_fd,
                   char *request_buf, int request_len,
                   char *resp_hdr, int hdr_len, long content_len,
                   long *use_counter, char *host, char *uri) {
    if (valid_caching(resp_hdr, host, uri)
        && request_len < REQUEST_MAX
        && content_len <= RESPONSE_SIZE - hdr_len) {
        /* Metadata */
        memcpy(entry->host, host, strlen(host) + 1);
        memcpy(entry->uri,  uri,  strlen(uri ) + 1);
        entry->timestamp = time(NULL);
        entry->max_age   = -1;
        char control[HOST_LEN+1];
        if (extract_cache_control(resp_hdr, control)) {
            char *ma = strcasestr(control, "max-age=");
            if (ma) entry->max_age = atoi(ma + strlen("max-age="));
        }
        /* Header + body */
        memcpy(entry->request, request_buf, request_len);
        entry->req_len = request_len;
        memcpy(entry->response, resp_hdr, hdr_len);
        int total = hdr_len;
        long rem = content_len;
        while (rem > 0 && total < RESPONSE_SIZE) {
            int n = read(server_fd, entry->response + total, RESPONSE_SIZE - total);
            if (n <= 0) break;
            write(client_fd, entry->response + total, n);
            total += n; rem -= n;
        }
        entry->resp_len = total;
        entry->count    = ++(*use_counter);
        entry->valid    = 1;
    } else {
        relay_response(server_fd, client_fd, content_len);
    }
}

int valid_caching(char *hdr, char *host, char *uri) {
    char control[HOST_LEN];
    if (!extract_cache_control(hdr, control)) return 1;
    char *p = control;
    while (p) {
        while (*p == ' ') p++;
        char *c = strchr(p, ',');
        int len = c ? c - p : strlen(p);
        if ((len==7  && strncasecmp(p,"private",7)==0) ||
            (len==8  && strncasecmp(p,"no-store",8)==0) ||
            (len==8  && strncasecmp(p,"no-cache",8)==0) ||
            (len==9  && strncasecmp(p,"max-age=0",9)==0) ||
            (len==15 && strncasecmp(p,"must-revalidate",15)==0) ||
            (len==16 && strncasecmp(p,"proxy-revalidate",16)==0)) {
            printf("Not caching %s %s\n", host, uri); fflush(stdout);
            return 0;
        }
        if (!c) break;
        p = c + 1;
    }
    return 1;
}

int extract_cache_control(char *header, char *control) {
    char *eoh = strstr(header, "\r\n\r\n");
    for (char *p = header; p < eoh; p = strstr(p, "\r\n") + 2) {
        if (strncasecmp(p, "Cache-Control: ", 15)==0) {
            p += 15;
            int l = strstr(p, "\r\n") - p;
            memcpy(control, p, l); control[l] = '\0';
            return 1;
        }
    }
    return 0;
}
