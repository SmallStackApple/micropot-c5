# Host unit tests for the pure (ESP-free) sources.
#
#   make          build and run everything
#
# Sources under test are compiled straight out of the components; stubs/
# provides the ESP/lwIP headers they reference.
CC      ?= gcc
CFLAGS  ?= -Wall -Wextra -Werror -Wno-missing-field-initializers -std=c11 -g
ROOT    := ../..

INC := -Istubs \
       -I$(ROOT)/components/mp_linuxfs/include \
       -I$(ROOT)/components/mp_core/include \
       -I$(ROOT)/components/mp_cfg/include \
       -I$(ROOT)/components/mp_log/include \
       -I$(ROOT)/components/mp_console_io/include \
       -I$(ROOT)/components/mp_http_ui/include \
       -I$(ROOT)/components/mp_linekit/include \
       -I$(ROOT)/components/mp_stack419/include \
       -I$(ROOT)/components/mp_stack419

TESTS := test_cfg test_crypt test_evt test_form test_linekit test_persona_cfg test_s419pkt \
         test_console_buffer test_console_editor

all: run

test_cfg: test_cfg.c $(ROOT)/components/mp_cfg/mp_cfg.c test_util.h
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(ROOT)/components/mp_cfg/mp_cfg.c

test_crypt: test_crypt.c $(ROOT)/components/mp_linuxfs/mp_crypt.c test_util.h
	$(CC) $(CFLAGS) -Wno-deprecated-declarations $(INC) -DMP_CRYPT_HOST -o $@ $< \
	    $(ROOT)/components/mp_linuxfs/mp_crypt.c -lcrypto

test_evt: test_evt.c $(ROOT)/components/mp_log/mp_evt.c test_util.h
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(ROOT)/components/mp_log/mp_evt.c

test_form: test_form.c $(ROOT)/components/mp_http_ui/mp_form.c test_util.h
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(ROOT)/components/mp_http_ui/mp_form.c

test_linekit: test_linekit.c $(ROOT)/components/mp_linekit/mp_linekit.c test_util.h
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(ROOT)/components/mp_linekit/mp_linekit.c

test_persona_cfg: test_persona_cfg.c $(ROOT)/components/mp_cfg/mp_cfg.c \
	$(ROOT)/components/mp_core/mp_brand.c $(ROOT)/components/mp_core/mp_persona.c \
	$(ROOT)/components/mp_core/mp_persona_cfg.c \
	$(ROOT)/components/mp_core/mp_persona_profiles.c \
	$(ROOT)/components/mp_core/mp_registry.c \
	$(ROOT)/components/mp_core/mp_util.c $(ROOT)/components/mp_core/mp_wprof.c \
	$(ROOT)/components/mp_stack419/s419_profile.c test_util.h
	$(CC) $(CFLAGS) $(INC) -o $@ $< \
	    $(ROOT)/components/mp_cfg/mp_cfg.c \
	    $(ROOT)/components/mp_core/mp_brand.c \
	    $(ROOT)/components/mp_core/mp_persona.c \
	    $(ROOT)/components/mp_core/mp_persona_cfg.c \
	    $(ROOT)/components/mp_core/mp_persona_profiles.c \
	    $(ROOT)/components/mp_core/mp_registry.c \
	    $(ROOT)/components/mp_core/mp_util.c \
	    $(ROOT)/components/mp_core/mp_wprof.c \
	    $(ROOT)/components/mp_stack419/s419_profile.c

test_s419pkt: test_s419pkt.c $(ROOT)/components/mp_stack419/s419_pkt.c test_util.h
	$(CC) $(CFLAGS) -Wno-unused-parameter -Wno-unused-function $(INC) \
	    -o $@ $< $(ROOT)/components/mp_stack419/s419_pkt.c

test_console_buffer: test_console_buffer.c $(ROOT)/components/mp_console_io/mp_console_buffer.c test_util.h
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(ROOT)/components/mp_console_io/mp_console_buffer.c

test_console_editor: test_console_editor.c $(ROOT)/components/mp_cli/mp_linenoise.c \
	$(ROOT)/components/mp_cli/mp_linenoise.h $(ROOT)/components/mp_console_io/mp_console_buffer.c test_util.h
	$(CC) $(CFLAGS) -Wno-unused-parameter -Wno-sign-compare -Wno-unused-variable \
	    -Wno-unused-function -Iconsole_stubs $(INC) -o $@ $< \
	    $(ROOT)/components/mp_console_io/mp_console_buffer.c

run: $(TESTS)
	@status=0; \
	for t in $(TESTS); do ./$$t || status=1; done; \
	if [ $$status -eq 0 ]; then echo "ALL HOST TESTS PASSED"; else echo "HOST TESTS FAILED"; fi; \
	exit $$status

clean:
	rm -f $(TESTS)

.PHONY: all run clean
