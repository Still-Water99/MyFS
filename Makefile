CC      = gcc
CFLAGS  = -Wall -Wextra -g $(shell pkg-config --cflags fuse3)
LDLIBS  = $(shell pkg-config --libs fuse3)

all: hello mkfs myfs fsck

hello: hello.c
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

# mkfs never mounts anything, so it doesn't link libfuse.
mkfs: mkfs.c fs.c fs.h myfs.h
	$(CC) $(CFLAGS) -o $@ mkfs.c fs.c

fsck: fsck.c fs.c fs.h myfs.h
	$(CC) $(CFLAGS) -o $@ fsck.c fs.c

myfs: main.c fs.c rm.c ops.c fs.h myfs.h
	$(CC) $(CFLAGS) -o $@ main.c fs.c rm.c ops.c $(LDLIBS)

# AddressSanitizer turns silent memory bugs (buffer overruns) into loud failures.
test_alloc: test_alloc.c fs.c fs.h myfs.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ test_alloc.c fs.c

test_dir: test_dir.c fs.c fs.h myfs.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ test_dir.c fs.c

# Images live in Linux $HOME: FUSE and fast I/O don't work well on /mnt/d.
test: mkfs fsck test_alloc test_dir test_file test_trunc test_rm test_rename test_fsck
	./mkfs $(HOME)/test.img
	head -c 16777216 /dev/urandom > $(HOME)/junk.img
	./test_alloc $(HOME)/test.img $(HOME)/junk.img
	./mkfs $(HOME)/test.img
	./test_dir $(HOME)/test.img
	./mkfs $(HOME)/test.img
	./test_file $(HOME)/test.img
	./mkfs $(HOME)/test.img
	./test_trunc $(HOME)/test.img
	./mkfs $(HOME)/test.img
	./test_rm $(HOME)/test.img
	./mkfs $(HOME)/test.img
	./test_rename $(HOME)/test.img
	./test_fsck $(HOME)/test.img

test_fsck: test_fsck.c fs.c fs.h myfs.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ test_fsck.c fs.c

test-fsck: mkfs fsck test_fsck
	./test_fsck $(HOME)/test.img

test_file: test_file.c fs.c fs.h myfs.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ test_file.c fs.c

test-file: mkfs test_file
	./mkfs $(HOME)/test.img
	./test_file $(HOME)/test.img

test_trunc: test_trunc.c fs.c fs.h myfs.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ test_trunc.c fs.c

test_rm: test_rm.c fs.c rm.c fs.h myfs.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ test_rm.c fs.c rm.c

test_rename: test_rename.c fs.c rm.c ops.c fs.h myfs.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ test_rename.c fs.c rm.c ops.c

test-rename: mkfs test_rename
	./mkfs $(HOME)/test.img
	./test_rename $(HOME)/test.img

test-trunc: mkfs test_trunc
	./mkfs $(HOME)/test.img
	./test_trunc $(HOME)/test.img

test-rm: mkfs test_rm
	./mkfs $(HOME)/test.img
	./test_rm $(HOME)/test.img

# Compiles the header alone, so the _Static_asserts in it act as the test.
check-header: myfs.h
	$(CC) -Wall -Wextra -fsyntax-only -x c myfs.h

clean:
	rm -f hello mkfs myfs test_alloc test_dir test_file test_trunc test_rm test_rename test_fsck fsck *.o

.PHONY: all check-header clean test test-file test-trunc test-rm test-rename test-fsck
