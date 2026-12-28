#ifndef NTCODE_MBEDTLS_CONFIG_H
#define NTCODE_MBEDTLS_CONFIG_H

/*
 * Minimal, Windows 2000 SP4 (NT 5.0)-safe mbedTLS 3.6 LTS configuration.
 *
 * Key NT 5.0 rules:
 *  - NO MBEDTLS_NET_C (uses getaddrinfo, which is XP+ only).
 *  - MBEDTLS_NO_PLATFORM_ENTROPY (never calls bcrypt.dll / BCryptGenRandom).
 *  - MBEDTLS_ENTROPY_HARDWARE_ALT -> mbedtls_hardware_poll() in tls_sock.c
 *    using Win2K-native CryptAcquireContextA + CryptGenRandom (advapi32.dll).
 *  - NO MBEDTLS_FS_IO, MBEDTLS_TIMING_C, MBEDTLS_THREADING_C.
 *  - NO MBEDTLS_HAVE_ASM (keep pure C99 for pentiumpro compatibility).
 */

/* System / platform */
#define MBEDTLS_HAVE_TIME
#define MBEDTLS_HAVE_TIME_DATE
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#define MBEDTLS_ERROR_C

/* Entropy & DRBG */
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_CTR_DRBG_C

/* TLS 1.2 + TLS 1.3 client */
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_PROTO_TLS1_3
#define MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE
#define MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL_ENABLED
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE
#define MBEDTLS_SSL_MAX_FRAGMENT_LENGTH
#define MBEDTLS_SSL_ALPN
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_SSL_SESSION_TICKETS
#define MBEDTLS_SSL_ENCRYPT_THEN_MAC
#define MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED

/* PSA Crypto (required for TLS 1.3 in mbedTLS 3.6) */
#define MBEDTLS_PSA_CRYPTO_C
#define MBEDTLS_PSA_CRYPTO_CLIENT

/* Symmetric ciphers & modes */
#define MBEDTLS_CIPHER_C
#define MBEDTLS_CIPHER_MODE_CBC
#define MBEDTLS_AES_C
#define MBEDTLS_GCM_C
#define MBEDTLS_CHACHA20_C
#define MBEDTLS_POLY1305_C
#define MBEDTLS_CHACHAPOLY_C

/* Message digests & KDF */
#define MBEDTLS_MD_C
#define MBEDTLS_SHA1_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_SHA384_C
#define MBEDTLS_SHA512_C
#define MBEDTLS_HKDF_C

/* Public-key / asymmetric crypto */
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_RSA_C
#define MBEDTLS_PKCS1_V15
#define MBEDTLS_PKCS1_V21
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_DP_SECP384R1_ENABLED
#define MBEDTLS_ECP_DP_SECP521R1_ENABLED
#define MBEDTLS_ECP_DP_CURVE25519_ENABLED
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ECP_NIST_OPTIM

/* X.509 & ASN.1 / PEM */
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_OID_C
#define MBEDTLS_BASE64_C
#define MBEDTLS_PEM_PARSE_C
#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_RSASSA_PSS_SUPPORT

/* Avoid pulling in unneeded heavyweight subsystems */
#undef MBEDTLS_NET_C
#undef MBEDTLS_FS_IO
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_THREADING_C
#undef MBEDTLS_SSL_SRV_C
#undef MBEDTLS_HAVE_ASM

/* Use MinGW's statically linked C99 snprintf/vsnprintf & stdlib calloc/free
 * so mbedTLS never references msvcrt's post-Win2K vsnprintf_s. */
#define MBEDTLS_PLATFORM_SNPRINTF_MACRO  snprintf
#define MBEDTLS_PLATFORM_VSNPRINTF_MACRO vsnprintf
#define MBEDTLS_PLATFORM_GMTIME_R_ALT
#undef MBEDTLS_PLATFORM_MEMORY

#endif /* NTCODE_MBEDTLS_CONFIG_H */
