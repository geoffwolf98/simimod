# PC tests: make -C host
CFLAGS ?= -O2 -Wall -Wextra
TOP = ..
INC = -I$(TOP)/src -I$(TOP)/third_party/micromod -I$(TOP)/third_party/csid -I$(TOP)/third_party/fatfs -I$(TOP)/third_party/tsf -I$(TOP)/third_party/libxmp-lite/include
XMP = $(wildcard $(TOP)/third_party/libxmp-lite/src/lite/lite-*.c)
SRC = smwav.c $(TOP)/src/modplay.c $(TOP)/third_party/micromod/micromod.c $(TOP)/src/sidplay.c $(TOP)/src/midiplay.c $(TOP)/src/basicfont.c $(TOP)/src/xmplay.c $(TOP)/src/xmstore.c $(TOP)/src/psstore.c
smwav: $(SRC) $(TOP)/third_party/csid/csid.c
	$(CC) $(CFLAGS) $(INC) -c -fsingle-precision-constant -w -o csid.o $(TOP)/third_party/csid/csid.c
	$(CC) $(CFLAGS) -w -DLIBXMP_CORE_PLAYER -DLIBXMP_STATIC -I$(TOP)/third_party/libxmp-lite/include -c $(XMP)
	$(CC) $(CFLAGS) $(INC) -DLIBXMP_STATIC -o $@ $(SRC) csid.o lite-*.o -lm
strmtest: strmtest.c $(TOP)/src/strmplay.c $(TOP)/src/drlibs.c
	$(CC) $(CFLAGS) -w -I$(TOP)/third_party/dr_libs -c -o drlibs.o $(TOP)/src/drlibs.c
	$(CC) $(CFLAGS) -I$(TOP)/src -I$(TOP)/third_party/dr_libs -o $@ strmtest.c $(TOP)/src/strmplay.c drlibs.o -lm
covertest: covertest.c $(TOP)/src/cover.c $(TOP)/third_party/tjpgd/tjpgd.c
	$(CC) $(CFLAGS) -I$(TOP)/src -I$(TOP)/third_party/tjpgd -o $@ covertest.c $(TOP)/src/cover.c $(TOP)/third_party/tjpgd/tjpgd.c
clean:
	rm -f smwav strmtest covertest csid.o lite-*.o drlibs.o fstest ftptest

FATFS = $(TOP)/third_party/fatfs/ff.c $(TOP)/third_party/fatfs/ffsystem.c $(TOP)/third_party/fatfs/ffunicode.c
fstest: fstest.c diskio_img.c $(TOP)/src/store.c $(TOP)/src/lencache.c $(TOP)/src/songlen.c $(TOP)/src/md5.c $(FATFS)
	$(CC) $(CFLAGS) -Wno-unused-parameter $(INC) -o $@ $^
ftptest: ftptest.c diskio_img.c $(TOP)/src/ftpd.c $(FATFS)
	$(CC) $(CFLAGS) -Wno-unused-parameter -Wno-format-truncation $(INC) -o $@ $^
