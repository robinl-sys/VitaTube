#include "tls.h"
#include "../log.h"

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509_vfy.h>
#include <stdio.h>
#include <stdlib.h>

/* The roots Google recommends for clients of its services, from
 * https://pki.goog/roots.pem. curl is only used for Google's servers.
 *
 * Keep this list short: OpenSSL creates several locks per certificate, each
 * made of 7 kernel semaphores, and the console runs out of them at around 90
 * certificates. After that no secure connection can be opened at all. For the
 * same reason the list is parsed once and shared by all connections. */
#define ROOTS_FILE "app0:assets/certs/google-roots.pem"
#define ROOTS_FILE_MAX (256 * 1024)

static X509_STORE *s_roots;

void vt_tls_init(void)
{
    if (s_roots) return;

    /* stays empty if anything below fails, which refuses every server */
    s_roots = X509_STORE_new();
    FILE *file = fopen(ROOTS_FILE, "rb");
    char *pem = file ? (char *)malloc(ROOTS_FILE_MAX) : NULL;
    size_t size = pem ? fread(pem, 1, ROOTS_FILE_MAX, file) : 0;
    if (file) fclose(file);

    BIO *bio = size ? BIO_new_mem_buf(pem, (int)size) : NULL;
    int count = 0;
    X509 *cert;
    while (bio && s_roots && (cert = PEM_read_bio_X509(bio, NULL, NULL, NULL)) != NULL) {
        if (X509_STORE_add_cert(s_roots, cert) == 1) ++count;
        X509_free(cert);
    }
    /* finding no further certificate is how the loop normally ends */
    unsigned long error = ERR_peek_last_error();
    if (error && ERR_GET_REASON(error) != PEM_R_NO_START_LINE) {
        char why[160];
        ERR_error_string_n(error, why, sizeof(why));
        vt_log(VT_LOG_ERROR, "[TLS] stopped reading certificates: %s", why);
    }
    ERR_clear_error();
    BIO_free(bio);
    free(pem);
    vt_log(VT_LOG_INFO, "[TLS] %d root certificates from %u bytes",
           count, (unsigned int)size);
}

/* Only reports why a certificate was refused; the decision stays OpenSSL's. */
static int report_refusal(int ok, X509_STORE_CTX *ctx)
{
    if (!ok) {
        vt_log(VT_LOG_ERROR, "[TLS] certificate refused at depth %d: %s",
               X509_STORE_CTX_get_error_depth(ctx),
               X509_verify_cert_error_string(X509_STORE_CTX_get_error(ctx)));
    }
    return ok;
}

static CURLcode use_roots(CURL *curl, void *ssl_ctx, void *user)
{
    (void)curl;
    (void)user;
    if (!s_roots) return CURLE_SSL_CACERT_BADFILE;
    SSL_CTX_set1_cert_store((SSL_CTX *)ssl_ctx, s_roots);
    SSL_CTX_set_verify((SSL_CTX *)ssl_ctx, SSL_VERIFY_PEER, report_refusal);
    return CURLE_OK;
}

void vt_curl_verify(CURL *curl)
{
    /* no file or directory for curl to load on its own */
    curl_easy_setopt(curl, CURLOPT_CAINFO, NULL);
    curl_easy_setopt(curl, CURLOPT_CAPATH, NULL);
    curl_easy_setopt(curl, CURLOPT_SSL_CTX_FUNCTION, use_roots);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
}
