CC = gcc
CFLAGS = -Wall -Wextra -O2 -std=c99
LDFLAGS = -lncurses

PREFIX ?= /usr/local

fileman: fileman.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

install: fileman
	install -Dm755 fileman $(DESTDIR)$(PREFIX)/bin/fileman

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/fileman

clean:
	rm -f fileman

.PHONY: install uninstall clean
