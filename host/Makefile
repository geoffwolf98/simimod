# PC tests: make -C host
CFLAGS ?= -O2 -Wall -Wextra
TOP = ..
INC = -I$(TOP)/src -I$(TOP)/third_party/micromod -I$(TOP)/third_party/csid
SRC = smwav.c $(TOP)/src/modplay.c $(TOP)/third_party/micromod/micromod.c $(TOP)/src/sidplay.c
smwav: $(SRC) $(TOP)/third_party/csid/csid.c
	$(CC) $(CFLAGS) $(INC) -c -fsingle-precision-constant -w -o csid.o $(TOP)/third_party/csid/csid.c
	$(CC) $(CFLAGS) $(INC) -o $@ $(SRC) csid.o -lm
clean:
	rm -f smwav csid.o
