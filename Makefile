CC = gcc
CFLAGS = -Wall -Wextra -g -std=c11
LDFLAGS =

TARGETS = oss worker
OBJS = oss.o worker.o

all: $(TARGETS)

oss: oss.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

worker: worker.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

oss.o: oss.c
	$(CC) $(CFLAGS) -c $<

worker.o: worker.c
	$(CC) $(CFLAGS) -c $<

clean:
	rm -f $(TARGETS) $(OBJS)
