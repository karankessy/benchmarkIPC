CC = gcc
CFLAGS = -Wall -Wextra -O2

all: pipe_demo unix_socket_server unix_socket_client tcp_server tcp_client

pipe_demo: pipe_demo.c
	$(CC) $(CFLAGS) -o pipe_demo pipe_demo.c

unix_socket_server: unix_socket_server.c
	$(CC) $(CFLAGS) -o unix_socket_server unix_socket_server.c

unix_socket_client: unix_socket_client.c
	$(CC) $(CFLAGS) -o unix_socket_client unix_socket_client.c

tcp_server: tcp_server.c
	$(CC) $(CFLAGS) -o tcp_server tcp_server.c

tcp_client: tcp_client.c
	$(CC) $(CFLAGS) -o tcp_client tcp_client.c

clean:
	rm -f pipe_demo unix_socket_server unix_socket_client tcp_server tcp_client

.PHONY: all clean
