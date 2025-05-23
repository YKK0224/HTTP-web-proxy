
CC       := gcc
CFLAGS   := -std=c11 -Wall -Wextra -Werror -pedantic -g
LDFLAGS  := 
TARGET   := htproxy
SRCS     := htproxy.c
OBJS     := $(SRCS:.c=.o)

.PHONY: all clean format lint

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJS)

format:
	clang-format -i *.c *.h

lint:
	cppcheck --enable=all --inconclusive --quiet --std=c11 .