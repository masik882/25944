CC = cc
LIBS = -lsocket -lnsl
PROGRAMS = server client client1 client2

all: $(PROGRAMS)

server: server.c socket_io.h Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ server.c $(LIBS) -lrt

client: client.c socket_io.h Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ client.c $(LIBS)

client1 client2: client
	ln -sf client $@

clean:
	rm -f $(PROGRAMS) task32.sock

