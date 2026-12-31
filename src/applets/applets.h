#ifndef NTCODE_APPLETS_H
#define NTCODE_APPLETS_H

#ifdef __cplusplus
extern "C" {
#endif

/* Dispatch BusyBox-style built-in applets: rg, curl, jq, sha256sum, sha1sum, md5sum, unzip. */
int nt_applet_main(const char *name, int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_APPLETS_H */
