CFLAGS = -Wall
# Write a .d file next to each object listing the headers it includes, so
# editing a header rebuilds what uses it. -MP keeps a deleted header from
# breaking the build.
DEPFLAGS = -MMD -MP

SRCS = emu2_parser.c murmur3.c xml_parser.c
OBJS := ${SRCS:.c=.o}
DEPS := $(OBJS:.o=.d) main.d

PYENV = pyenv
PYENV_PYTHON = $(PYENV)/bin/python
SYSTEM_PYTHON = $(or $(shell which python3), $(shell which python))

all: parse

# The sample program prints the library's diagnostics to stderr (see
# emu2_log.h); by default the library is silent.
parse: CPPFLAGS += -DEMU2_LOG_STDERR
parse: main.o $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

%.o: %.c
	$(CC) $(CPPFLAGS) $(DEPFLAGS) $(CFLAGS) -c -o $@ $<

# emu2_tags.h is generated, so it must be listed here: before the first build
# there's no .d file to say these objects need it.
main.o emu2_parser.o: emu2_tags.h

-include $(DEPS)

# Ideally the there would be no submake invocation, but this seems to be the
# simplest way to trigger the dependency when it's actually needed. Including
# pyenv in emu2_tags.h dependencies causes it to be triggered even when
# emu2_tags.h does not need updating.
emu2_tags.h: emu2_tags.txt
	@echo "Generating $@"
	$(MAKE) pyenv
	@cat $< | $(PYENV_PYTHON) utils/gen.py > $@
	@echo "$@ updated, remember to commit the new version"

$(PYENV_PYTHON):
	$(SYSTEM_PYTHON) -m venv $(PYENV)
	$(PYENV_PYTHON) -m pip install --upgrade pip
	$(PYENV_PYTHON) -m pip install -r utils/requirements.txt

pyenv: $(PYENV_PYTHON)

.PHONY: pyenv

TEST_BIN = tests/test_parser
TEST_CFLAGS = -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined

$(TEST_BIN): tests/test_parser.c $(SRCS) *.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(TEST_CFLAGS) -I. -o $@ tests/test_parser.c $(SRCS)

# Also fails if anything is written to stdout: the library must stay silent
# unless logging is enabled.
test: $(TEST_BIN)
	@out=$$(./$(TEST_BIN) sample_data/sample.txt) || exit 1; \
	if [ -n "$$out" ]; then echo "FAIL: library wrote to stdout:"; echo "$$out" | head -5; exit 1; fi

.PHONY: test

clean:
	rm -f *.o *.d parse $(TEST_BIN)
	rm -rf $(PYENV)

.PHONY: clean