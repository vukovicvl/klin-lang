# Klin build. `cc src/*.c -o klinc` must always work — no dependencies but libc.

PREFIX ?= $(HOME)/.local
CFLAGS = -std=c11 -g -Wall -Wextra -Werror -pedantic

klinc: src/*.c src/klin.h
	$(CC) $(CFLAGS) src/*.c -o klinc

install: klinc
	install -d "$(DESTDIR)$(PREFIX)/bin" "$(DESTDIR)$(PREFIX)/share/klin/std"
	install -m 755 klinc "$(DESTDIR)$(PREFIX)/bin/klinc"
	install -m 644 std/*.kln "$(DESTDIR)$(PREFIX)/share/klin/std/"

examples-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/examples_test.sh

test: klinc examples-test arena-test harness-test abi-test aggregate-abi-test c-interop-test slice-test union-test optional-test error-test defer-test module-test float-test stdlib-arena-test stdlib-test stats-test selfhost-lexer-test selfhost-types-test selfhost-declaration-test selfhost-check-test selfhost-parser-test selfhost-loader-test selfhost-writer-test selfhost-machine-test selfhost-codegen-test
	@sh tests/run.sh

tests/tmp/check_exit: tests/check_exit.c
	@mkdir -p tests/tmp
	$(CC) $(CFLAGS) tests/check_exit.c -o tests/tmp/check_exit

harness-test: klinc tests/tmp/check_exit
	@sh tests/harness_test.sh

abi-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/abi_test.sh

aggregate-abi-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/aggregate_abi_test.sh

c-interop-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/c_interop_test.sh

slice-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/slice_test.sh

union-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/union_test.sh

optional-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/optional_test.sh

error-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/error_test.sh

defer-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/defer_test.sh

module-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/module_test.sh

float-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/float_test.sh

stdlib-arena-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/stdlib_arena_test.sh

stdlib-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/stdlib_test.sh

stats-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/stats_test.sh

selfhost-lexer-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/selfhost_lexer_test.sh

selfhost-types-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/selfhost_types_test.sh

selfhost-declaration-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/selfhost_declaration_test.sh

selfhost-check-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/selfhost_check_test.sh

selfhost-parser-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/selfhost_parser_test.sh

selfhost-loader-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/selfhost_loader_test.sh

selfhost-writer-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/selfhost_writer_test.sh

selfhost-machine-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/selfhost_machine_test.sh

selfhost-codegen-test: klinc tests/tmp/check_exit
	@CC="$(CC)" sh tests/selfhost_codegen_test.sh

bootstrap: klinc tests/tmp/check_exit
	@CC="$(CC)" sh scripts/bootstrap.sh

# The arena has its own C unit test (it can't live in src/ — rule 1 says
# `cc src/*.c -o klinc` must always work, and a second main() would break that).
arena-test: src/arena.c src/klin.h tests/arena_test.c
	@mkdir -p tests/tmp
	$(CC) $(CFLAGS) -Isrc src/arena.c tests/arena_test.c -o tests/tmp/arena_test
	@tests/tmp/arena_test

clean:
	rm -f klinc
	rm -rf tests/tmp

.PHONY: install examples-test test bootstrap clean arena-test harness-test abi-test aggregate-abi-test c-interop-test slice-test union-test optional-test error-test defer-test module-test float-test stdlib-arena-test stdlib-test stats-test selfhost-lexer-test selfhost-types-test selfhost-declaration-test selfhost-check-test selfhost-parser-test selfhost-loader-test selfhost-writer-test selfhost-machine-test selfhost-codegen-test
