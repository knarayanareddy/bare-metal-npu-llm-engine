CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic -Werror

all: runtime_contract_test

runtime_contract_test: runtime_contract_test.c ../runtime/s23_gguf.c ../runtime/s23_model_repository.c ../runtime/s23_scheduler.c ../runtime/s23_backend.c ../runtime/s23_tokenizer.c
	$(CC) $(CFLAGS) -I../runtime -I../hexagon/kernels -o $@ runtime_contract_test.c \
	  ../runtime/s23_gguf.c ../runtime/s23_model_repository.c ../runtime/s23_scheduler.c \
	  ../runtime/s23_backend.c ../runtime/s23_tokenizer.c

clean:
	rm -f runtime_contract_test

.PHONY: all clean
