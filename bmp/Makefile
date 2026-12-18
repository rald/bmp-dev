.PHONY: all clean

all: bmp.exe

bmp.exe: bmp.cpp libminiaudio.a
	g++ -s -Os -std=c++17 bmp.cpp -o bmp.exe -I. -I../../fltk/include -I../../fltk/include/FL/images -L. -L../../fltk/lib -mwindows -lfltk_images -lfltk_jpeg -lfltk_png -lfltk_z -lfltk -lminiaudio -lgdiplus -lole32 -luuid -lcomctl32 -lws2_32 -lwinspool

libminiaudio.a: miniaudio.o
	ar rcs libminiaudio.a miniaudio.o

miniaudio.o: miniaudio.c miniaudio.h
	gcc -c miniaudio.c -o miniaudio.o

clean:
	rm -f bmp.exe libminiaudio.a miniaudio.o

