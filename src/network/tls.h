#ifndef VITATUBE_TLS_H
#define VITATUBE_TLS_H

#include <curl/curl.h>

/* Read the trusted root certificates. Call once, before any other thread. */
void vt_tls_init(void);

/* Make this handle check the server's certificate and name. The console's
 * clock has to be roughly right for connections to succeed. */
void vt_curl_verify(CURL *curl);

#endif
