#ifndef NTCODE_CA_BUNDLE_DATA_H
#define NTCODE_CA_BUNDLE_DATA_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Null-terminated PEM bundle suitable for mbedtls_x509_crt_parse(). */
extern const unsigned char ntcode_ca_bundle[];
/* Length in bytes including the trailing NUL terminator. */
extern const size_t ntcode_ca_bundle_len;
/* Number of X.509 certificates embedded in ntcode_ca_bundle. */
extern const size_t ntcode_ca_cert_count;

#ifdef __cplusplus
}
#endif

#endif /* NTCODE_CA_BUNDLE_DATA_H */
