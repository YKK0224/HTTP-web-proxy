all: htproxy

htproxy: htproxy.o
	gcc -Wall -o htproxy htproxy.o

htproxy.o: htproxy.c
	gcc -Wall -c htproxy.c

clean:
	rm -f htproxy *.o