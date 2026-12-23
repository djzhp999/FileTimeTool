CC      := x86_64-w64-mingw32-gcc
RC      := x86_64-w64-mingw32-windres

TARGET  := build/FileTimeTool.exe
SRC     := src/main.c
OBJ     := build/main.o
RES_OBJ := build/app.res.o

CFLAGS  := -O2 -std=c11 -Wall -Wextra -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00
LDFLAGS := -municode -mwindows -static-libgcc
LIBS    := -lcomctl32 -lcomdlg32 -lshell32 -lole32 -luser32 -lgdi32 -luxtheme

.PHONY: all clean icon

all: $(TARGET)

icon:
	python3 tools/make_icon.py

$(TARGET): $(OBJ) $(RES_OBJ) | build
	$(CC) $(OBJ) $(RES_OBJ) -o $@ $(LDFLAGS) $(LIBS)

build:
	mkdir -p build

$(OBJ): $(SRC) src/resource.h | build
	$(CC) $(CFLAGS) -c $(SRC) -o $@

$(RES_OBJ): src/app.rc src/resource.h src/app.manifest assets/app.ico | build
	cd src && $(RC) -I . --codepage=65001 -O coff app.rc -o ../$(RES_OBJ)

clean:
	rm -rf build
