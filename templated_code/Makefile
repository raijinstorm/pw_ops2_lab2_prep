override CFLAGS=-std=c17 -Wall -Wextra -Wshadow -Wvla -Wno-unused-parameter -Wno-unused-const-variable -g -O0 -fsanitize=address,undefined,leak
override LDLIBS=-pthread -lrt

ifdef CI
override CFLAGS=-std=c17 -Wall -Wextra -Wshadow -Wvla -Werror -Wno-unused-parameter -Wno-unused-const-variable
endif

TEMPLATES=anon_shm_fork named_shm_gate named_shm_prodcons mmap_file named_shm_server named_shm_client

.PHONY: all clean

all: ${TEMPLATES}

%: %.c sync_common.h
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -f ${TEMPLATES}
