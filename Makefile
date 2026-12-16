CC = /opt/amiga/bin/m68k-amigaos-gcc
CFLAGS = -noixemul -U__libnix__ -m68020 -msoft-float -O1 -s -Wall -Wextra
LDFLAGS = -noixemul -m68020 -msoft-float -s
LIBS = -lamiga

TARGET = StartupMerge
SRCS = main.c startup_parser.c
HDRS = startup_parser.h
OBJS = $(SRCS:.c=.o)

.PHONY: all clean

all: $(TARGET)
	python3 ~/Amiga/Projects/make_icon.py $(TARGET) 65536

$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) -o $(TARGET) $(OBJS) $(LIBS)

%.o: %.c $(HDRS)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET) $(TARGET).info
