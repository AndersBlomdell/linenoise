LINENOISE_NEW_C=linenoise-core.c linenoise-completions.c linenoise-history.c \
                linenoise-posix.c
LINENOISE_NEWH=linenoise-core.h linenoise-completions.h linenoise-history.h \
	    linenoise-internal.h
LINENOISE_C=linenoise.c
LINENOISE_H=linenoise.h

all: linenoise-example-new linenoise-example linenoise-test

linenoise-example-new: $(LINENOISE_NEW_H) $(LINENOISE_NEW_C) \
		       example-new.c
	$(CC) -Wall -W -Os -g -o $@ $(LINENOISE_NEW_C) example-new.c

linenoise-example: $(LINENOISE_H) $(LINENOISE_C) example.c
	$(CC) -Wall -W -Os -g -o $@ $(LINENOISE_C) example.c

linenoise-test: linenoise-test.c linenoise-example
	$(CC) -Wall -W -Os -g -o linenoise-test linenoise-test.c

test: linenoise-test linenoise-example
	./linenoise-test

clean:
	rm -f linenoise-example linenoise-example-new linenoise-test
