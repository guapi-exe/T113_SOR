#include "sealed_core.h"
#include <openssl/evp.h>
#include <openssl/crypto.h>
#ifdef DSC_EMBEDDED_ED25519
#include "optional/monocypher-ed25519.h"
#endif
#include <stdio.h>
#include <string.h>

/* The domain includes the device family, payload path and both versions.
 * The signature authenticates the exact sealed bytes before decryption.
 * Nothing in the transport manifest selects a trusted key or algorithm. */
int dsc_open_core(unsigned char *image, size_t size, const char *base, const char *version,
                  const unsigned char vendor[32], const unsigned char key[32]) {
    unsigned char digest[EVP_MAX_MD_SIZE], tail[EVP_MAX_BLOCK_LENGTH];
    char domain[160];
    EVP_MD_CTX *md = NULL;
#ifndef DSC_EMBEDDED_ED25519
    EVP_PKEY *pk = NULL;
#endif
    EVP_CIPHER_CTX *aes = NULL;
    unsigned int digest_len = 0;
    int n, len, done, ok = 0;
    if (size < DSC_CORE_OVERHEAD + 84u || size > 8u*1024u*1024u ||
        memcmp(image, "DSCENC01", 8) || !strcmp(base, version)) return 0;
    n = snprintf(domain, sizeof domain, "DSCENC01\nt113-s3\nbin/t113-desk\n%s\n%s\n", base, version);
    if (n < 0 || (size_t)n >= sizeof domain) return 0;
    len = (int)(size - DSC_CORE_OVERHEAD);
    md = EVP_MD_CTX_new();
    if (!md || EVP_DigestInit_ex(md, EVP_sha256(), NULL) != 1 ||
        EVP_DigestUpdate(md, domain, (size_t)n) != 1 ||
        EVP_DigestUpdate(md, image, size - 64) != 1 ||
        EVP_DigestFinal_ex(md, digest, &digest_len) != 1 || digest_len != 32) goto finish;
#ifdef DSC_EMBEDDED_ED25519
    /* The Tina system libcrypto includes AES-GCM, but no Ed25519 provider. */
    if (crypto_ed25519_check(image + size - 64, vendor, digest, digest_len)) goto finish;
#else
    pk = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, vendor, 32);
    if (!pk || EVP_MD_CTX_reset(md) != 1 || EVP_DigestVerifyInit(md, NULL, NULL, NULL, pk) != 1 ||
        EVP_DigestVerify(md, image + size - 64, 64, digest, digest_len) != 1) goto finish;
#endif
    aes = EVP_CIPHER_CTX_new();
    if (!aes || EVP_DecryptInit_ex(aes, EVP_aes_256_gcm(), NULL, key, image + 8) != 1 ||
        EVP_DecryptUpdate(aes, NULL, &done, (const unsigned char *)domain, n) != 1 ||
        EVP_DecryptUpdate(aes, image + 20, &done, image + 20, len) != 1 || done != len ||
        EVP_CIPHER_CTX_ctrl(aes, EVP_CTRL_GCM_SET_TAG, 16, image + size - 80) != 1 ||
        EVP_DecryptFinal_ex(aes, tail, &done) != 1 || done != 0) goto finish;
    ok = 1;
finish:
    if (!ok) OPENSSL_cleanse(image + 20, (size_t)len);
    EVP_CIPHER_CTX_free(aes);
    EVP_MD_CTX_free(md);
#ifndef DSC_EMBEDDED_ED25519
    EVP_PKEY_free(pk);
#endif
    return ok;
}
