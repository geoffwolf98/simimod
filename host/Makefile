# PC tests: make -C host
CFLAGS ?= -O2 -Wall -Wextra
TOP = ..
INC = -I$(TOP)/src -I$(TOP)/third_party/micromod
smwav: smwav.c $(TOP)/src/modplay.c $(TOP)/third_party/micromod/micromod.c
	$(CC) $(CFLAGS) $(INC) -o $@ $^
clean:
	rm -f smwav
