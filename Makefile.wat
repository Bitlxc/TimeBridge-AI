# Makefile.wat - Open Watcom build for the Win9x AI Agent.
#
# Usage (from a Watcom shell):
#     wmake -f Makefile.wat
#
# Produces: agent.exe  (a native Win9x GUI executable)
#
# Why Watcom: it still targets Win95/98/ME cleanly and its CRT does not
# call NT-only imports (EncodePointer, GetTickCount64, ...) that crash on
# boot under Win9x. Build with the supplied mbedtls_config.h which trims
# mbedTLS down to a TLS 1.2 client suitable for old hardware.

CC      = wcc386
LINK    = wlink
RC      = wrc

# mbedTLS is expected unpacked at third_party/mbedtls with its library
# sources under third_party/mbedtls/library and headers under
# third_party/mbedtls/include.
MBED    = third_party/mbedtls
INCS    = -i=src -i=$(MBED)/include
DEFS    = -DMBEDTLS_CONFIG_FILE="<mbedtls_config.h>" -i=src

# -bt=nt builds a Win32 PE; it runs on Win9x too. -bw is GUI subsystem at
# link time. -5r = Pentium, register calling; -ox optimize; -zq quiet.
CFLAGS  = -bt=nt -5r -ox -zq -wx $(INCS) $(DEFS)

OBJDIR  = build
APP_OBJS = &
    $(OBJDIR)/str.obj &
    $(OBJDIR)/json.obj &
    $(OBJDIR)/compat.obj &
    $(OBJDIR)/config.obj &
    $(OBJDIR)/net.obj &
    $(OBJDIR)/http.obj &
    $(OBJDIR)/agent.obj &
    $(OBJDIR)/mdrtf.obj &
    $(OBJDIR)/worker.obj &
    $(OBJDIR)/ui.obj

# A curated subset of mbedTLS objects sufficient for a TLS1.2 client.
# (List trimmed to what the config enables; extras are harmless if added.)
TLS_OBJS = &
    $(OBJDIR)/aes.obj $(OBJDIR)/aesni.obj $(OBJDIR)/bignum.obj &
    $(OBJDIR)/ccm.obj $(OBJDIR)/cipher.obj $(OBJDIR)/cipher_wrap.obj &
    $(OBJDIR)/ctr_drbg.obj $(OBJDIR)/ecdh.obj $(OBJDIR)/ecp.obj &
    $(OBJDIR)/ecp_curves.obj $(OBJDIR)/entropy.obj $(OBJDIR)/entropy_poll.obj &
    $(OBJDIR)/gcm.obj $(OBJDIR)/md.obj $(OBJDIR)/md5.obj &
    $(OBJDIR)/oid.obj $(OBJDIR)/pem.obj $(OBJDIR)/pk.obj &
    $(OBJDIR)/pk_wrap.obj $(OBJDIR)/pkparse.obj $(OBJDIR)/platform.obj &
    $(OBJDIR)/platform_util.obj $(OBJDIR)/rsa.obj $(OBJDIR)/rsa_alt_helpers.obj &
    $(OBJDIR)/sha1.obj $(OBJDIR)/sha256.obj $(OBJDIR)/sha512.obj &
    $(OBJDIR)/ssl_client.obj $(OBJDIR)/ssl_ciphersuites.obj &
    $(OBJDIR)/ssl_msg.obj $(OBJDIR)/ssl_tls.obj $(OBJDIR)/ssl_tls12_client.obj &
    $(OBJDIR)/x509.obj $(OBJDIR)/x509_crt.obj $(OBJDIR)/asn1parse.obj &
    $(OBJDIR)/constant_time.obj $(OBJDIR)/error.obj

all: $(OBJDIR) agent.exe

$(OBJDIR):
    @if not exist $(OBJDIR) mkdir $(OBJDIR)

# --- app objects ---
$(OBJDIR)/str.obj:    src/str.c
    $(CC) $(CFLAGS) -fo=$@ src/str.c
$(OBJDIR)/json.obj:   src/json.c
    $(CC) $(CFLAGS) -fo=$@ src/json.c
$(OBJDIR)/compat.obj: src/compat.c
    $(CC) $(CFLAGS) -fo=$@ src/compat.c
$(OBJDIR)/config.obj: src/config.c
    $(CC) $(CFLAGS) -fo=$@ src/config.c
$(OBJDIR)/net.obj:    src/net.c
    $(CC) $(CFLAGS) -fo=$@ src/net.c
$(OBJDIR)/http.obj:   src/http.c
    $(CC) $(CFLAGS) -fo=$@ src/http.c
$(OBJDIR)/agent.obj:  src/agent.c
    $(CC) $(CFLAGS) -fo=$@ src/agent.c
$(OBJDIR)/mdrtf.obj:  src/mdrtf.c
    $(CC) $(CFLAGS) -fo=$@ src/mdrtf.c
$(OBJDIR)/worker.obj: src/worker.c
    $(CC) $(CFLAGS) -fo=$@ src/worker.c
$(OBJDIR)/ui.obj:     src/ui.c
    $(CC) $(CFLAGS) -fo=$@ src/ui.c

# --- mbedTLS objects (pattern rule) ---
.c{$(MBED)/library}.obj:
    $(CC) $(CFLAGS) -fo=$@ $<

app.res: src/app.rc
    $(RC) -r -fo=app.res -i=src src/app.rc

agent.exe: $(APP_OBJS) $(TLS_OBJS) app.res
    $(LINK) system nt_win &
        name agent.exe &
        file { $(APP_OBJS) $(TLS_OBJS) } &
        library ws2_32.lib, user32.lib, gdi32.lib, kernel32.lib, &
                comdlg32.lib, comctl32.lib, advapi32.lib &
        option resource=app.res &
        option quiet

clean: .SYMBOLIC
    @if exist $(OBJDIR) rmdir /s /q $(OBJDIR)
    @if exist app.res del app.res
    @if exist agent.exe del agent.exe
