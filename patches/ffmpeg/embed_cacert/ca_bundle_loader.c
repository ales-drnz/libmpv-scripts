/* Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
 * All rights reserved.
 * Use of this source code is governed by BSD 3-Clause license that can be
 * found in the LICENSE file. */

#include "ca_bundle.h"

#include <string.h>

#include <openssl/err.h>
#include <openssl/x509.h>

int ff_load_embedded_ca(SSL_CTX *ctx)
{
    const unsigned char *p = ff_ca_bundle_der;
    const unsigned char *end = p + ff_ca_bundle_der_len;
    X509_STORE *store;
    X509 *x;
    int n = 0;

    if (!ctx)
        return -1;
    store = SSL_CTX_get_cert_store(ctx);
    if (!store)
        return -1;

    /* The first line is Mozilla's date, as text. */
    p = memchr(p, '\n', end - p);
    if (!p)
        return -1;
    p++;

    /* d2i_X509 advances p across the concatenated roots. */
    while (p < end && (x = d2i_X509(NULL, &p, end - p))) {
        /* A duplicate add fails harmlessly — the root is already trusted. */
        if (X509_STORE_add_cert(store, x) == 1)
            n++;
        X509_free(x); /* the store holds its own reference */
    }
    ERR_clear_error();
    return n > 0 ? 0 : -1;
}
