"""Patches libssh 0.11.1 (src/misc.c, ssh_analyze_banner) to read OpenSSH 10 and later: it took the
minor version from a fixed place after a one-digit major, so "OpenSSH_10.0" was no OpenSSH, and
libssh then refused channels to Unix sockets (direct-streamlocal) with "We're not connected to an
OpenSSH server!". The minor version is read after the dot that ends the major one instead.
  libssh-openssh10.py LIBSSH-SOURCE-DIR"""
import pathlib, sys
path = pathlib.Path(sys.argv[1]) / "src" / "misc.c"
text = path.read_text()
old_declaration = "        char *tmp = NULL;\n        unsigned long int major = 0UL;"
new_declaration = "        char *tmp = NULL;\n        char *minor_start = NULL;\n        unsigned long int major = 0UL;"
old_minor = ("            minor = strtoul(openssh + 10, &tmp, 10);\n"
             "            if ((tmp == (openssh + 10)) ||")
new_minor = ("            minor_start = (*tmp == '.') ? tmp + 1 : tmp;\n"
             "            minor = strtoul(minor_start, &tmp, 10);\n"
             "            if ((tmp == minor_start) ||")
if new_minor in text:
    sys.exit(0)  # Patched already.
if text.count(old_declaration) != 1 or text.count(old_minor) != 1:
    sys.exit("libssh-openssh10.py: src/misc.c is not the expected 0.11.1 text")
path.write_text(text.replace(old_declaration, new_declaration).replace(old_minor, new_minor))
