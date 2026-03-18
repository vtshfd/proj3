CC = gcc
CFLAGS = -Wall -Wextra -std=c11

all: oss worker

oss: oss.o
	$(CC) $(CFLAGS) -o oss oss.o

worker: worker.o
	$(CC) $(CFLAGS) -o worker worker.o

oss.o: oss.c shared.h
	$(CC) $(CFLAGS) -c oss.c

worker.o: worker.c shared.h
	$(CC) $(CFLAGS) -c worker.c

clean:
	rm -f *.o oss worker
