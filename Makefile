LINENOISE_C=linenoise.c linenoise-completions.c
LINENOISE_H=linenoise.h linenoise-completions.h linenoise-internal.h

all: linenoise-example linenoise-test

linenoise-example: $(LINENOISE_H) $(LINENOISE_C) example.c
	$(CC) -Wall -W -Os -g -o linenoise-example $(LINENOISE_C) example.c

linenoise-test: linenoise-test.c linenoise-example
	$(CC) -Wall -W -Os -g -o linenoise-test linenoise-test.c

test: linenoise-test linenoise-example
	./linenoise-test

clean:
	rm -f linenoise-example linenoise-test
