#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""Leave in OpenSSL only what a TLS client or server can reach.

FFmpeg's tls_openssl.c is the only user of OpenSSL here: TLS over a
socket, X.509 verification, PEM certificates and keys. libcrypto also
registers algorithms, key encoders and certificate extensions in tables
that no configure option trims, and what a table names the linker keeps.

- The provider tables lose the entries no TLS handshake, certificate
  check or PEM key can fetch. Every cipher, group and signature of the
  ClientHello stays.
- The base provider, a second copy of the encoder and decoder tables that
  only a configuration file can name, goes.
- With no-dtls the tests for a DTLS connection become the constant 0, so
  the compiler drops the DTLS half of the state machine.
- The X.509 extension table keeps the extensions that OpenSSL reads
  itself while it checks a certificate or a CRL.
- The password ciphers of an encrypted private key go: FFmpeg gives no
  password, and without a console to ask for one the key is refused first.
- With no-autoload-config libssl does not look for the system defaults of
  openssl.cnf either.
- X509_STORE_set_default_paths() no longer adds the OSSL_STORE lookup,
  which does nothing without a URI. The CA file and directory stay.

Usage:
    python3 patch_openssl_tls_only.py <openssl-source-dir>
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "_lib"))
import anchor  # noqa: E402

NAME = "patch_openssl_tls_only"
MARKER = "MAK_TLS_ONLY_V1"
NOTE = f"/* {MARKER}: see libmpv-scripts, patches/openssl. */\n"

# Entries of the tables of defltprov.c, by the name after PROV_NAMES_.
PROVIDER = {
    "deflt_digests": r"SHA2_256_192|KECCAK_\d+|CSHAKE_KECCAK_\d+|CSHAKE_\d+|ML_DSA_MU",
    "deflt_ciphers": r"AES_\d+_(?:CBC_CTS|OFB|CFB|CFB1|CFB8|XTS|WRAP|WRAP_PAD|WRAP_INV|WRAP_PAD_INV"
                     r"|CBC_HMAC_SHA\d+(?:_ETM)?)|DES3_WRAP|DES_EDE3_(?:ECB|OFB|CFB|CFB8|CFB1)"
                     r"|DES_EDE_(?:ECB|CBC|OFB|CFB)|ChaCha20",
    "deflt_macs": r"GMAC|KMAC_\d+|POLY1305",
    "deflt_keyexch": r"TLS1_PRF|HKDF",
    "deflt_rands": r"HASH_DRBG|HMAC_DRBG|TEST_RAND",
    "deflt_signature": r"RSA_SHA\w+|ECDSA_SHA\w+|ED25519ph|ED25519ctx|ED448ph|POLY1305",
    "deflt_asym_kem": r"RSA|X25519|X448|EC",
    "deflt_keymgmt": r"DHX|TLS1_PRF|HKDF|POLY1305",
}


def provider_tables(p):
    rel = "providers/defltprov.c"
    for table, names in PROVIDER.items():
        def trim(m):
            body, n = re.subn(
                r"^ {4}(?:ALGC?\(|\{ )PROV_NAMES_(?:" + names + r"),[^;]*?(?:\)| \}),\n",
                "", m.group(0), flags=re.M)
            if not n:
                p.fail(f"{rel}: no entry of {table} to remove")
            return body
        p.regex(rel, r"^static const OSSL_ALGORITHM(?:_CAPABLE)? " + table +
                r"\[\] = \{\n.*?^\};\n", trim, label=table, flags=re.M | re.S)
    p.edit(rel, "#include <string.h>\n", NOTE + "#include <string.h>\n")


def coders(p):
    # A TLS server without a certificate signs one for itself, which writes
    # its public key: the DER SubjectPublicKeyInfo is the one encoder used.
    p.regex("providers/encoders.inc",
            r'^ENCODER(?:_TEXT|_w_structure)?\((?! *"(?:RSA|RSA-PSS|EC|ED25519|ED448)",[^)]*'
            r'der, SubjectPublicKeyInfo\))[^)]*\),\n', "", label="encoders",
            times=anchor.ALL, flags=re.M)
    p.regex("providers/decoders.inc",
            r'^DECODER(?:_w_structure)?\((?: *"(?:DH|DHX|X25519|X448|ML-KEM-\d+)"'
            r'|"\w+", (?:msblob|pvk))[^)]*\),\n', "", label="decoders",
            times=anchor.ALL, flags=re.M)
    p.edit("crypto/provider_predefined.c",
           '    { "base", NULL, ossl_base_provider_init, NULL, 0 },\n', "")


def no_dtls(p):
    p.edits("ssl/ssl_local.h", [
        ("/* Check if an SSL structure is using DTLS */\n"
         "#define SSL_CONNECTION_IS_DTLS(s) \\\n"
         "    (SSL_CONNECTION_GET_SSL(s)->method->ssl3_enc->enc_flags & SSL_ENC_FLAG_DTLS)\n",
         NOTE +
         "#ifdef OPENSSL_NO_DTLS\n"
         "#define SSL_CONNECTION_IS_DTLS(s) 0\n"
         "#else\n"
         "#define SSL_CONNECTION_IS_DTLS(s) \\\n"
         "    (SSL_CONNECTION_GET_SSL(s)->method->ssl3_enc->enc_flags & SSL_ENC_FLAG_DTLS)\n"
         "#endif\n"),
        ("#define SSL_CTX_IS_DTLS(ctx) \\\n"
         "    ((ctx->method->ssl3_enc->enc_flags & SSL_ENC_FLAG_DTLS) != 0)\n",
         "#ifdef OPENSSL_NO_DTLS\n"
         "#define SSL_CTX_IS_DTLS(ctx) 0\n"
         "#else\n"
         "#define SSL_CTX_IS_DTLS(ctx) \\\n"
         "    ((ctx->method->ssl3_enc->enc_flags & SSL_ENC_FLAG_DTLS) != 0)\n"
         "#endif\n"),
    ])


# The extensions that crypto/x509 decodes itself, in the order of their NID.
EXTENSIONS = """
netscape_cert_type ASN1_BIT_STRING
subject_key_identifier ASN1_OCTET_STRING
key_usage ASN1_BIT_STRING
subject_alt_name GENERAL_NAMES
issuer_alt_name GENERAL_NAMES
basic_constraints BASIC_CONSTRAINTS
crl_number ASN1_INTEGER
certificate_policies CERTIFICATEPOLICIES
authority_key_identifier AUTHORITY_KEYID
crl_distribution_points CRL_DIST_POINTS
ext_key_usage EXTENDED_KEY_USAGE
delta_crl ASN1_INTEGER
crl_reason ASN1_ENUMERATED
invalidity_date ASN1_GENERALIZEDTIME
policy_constraints POLICY_CONSTRAINTS
proxyCertInfo PROXY_CERT_INFO_EXTENSION
name_constraints NAME_CONSTRAINTS
policy_mappings POLICY_MAPPINGS
inhibit_any_policy ASN1_INTEGER
issuing_distribution_point ISSUING_DIST_POINT
certificate_issuer GENERAL_NAMES
freshest_crl CRL_DIST_POINTS
""".split()


def extensions(p):
    # The methods of the sources also print and parse each extension: these
    # carry its ASN.1 type alone, which is all that decoding needs.
    names, items = EXTENSIONS[::2], EXTENSIONS[1::2]
    table = "".join(f"    &mak_ext[{i}],\n" for i in range(len(names)))
    methods = "".join(f"    {{ NID_{n}, 0, ASN1_ITEM_ref({i}) }},\n" for n, i in zip(names, items))
    p.regex("crypto/x509/standard_exts.h",
            r"^static const X509V3_EXT_METHOD \*const standard_exts\[\] = \{\n.*?^\};\n",
            NOTE + "static const X509V3_EXT_METHOD mak_ext[] = {\n" + methods + "};\n\n"
            "static const X509V3_EXT_METHOD *const standard_exts[] = {\n" + table + "};\n",
            label="standard_exts", flags=re.M | re.S)


def dtls_methods(p):
    # FFmpeg and libssl name these three without asking whether DTLS is there.
    rel = "ssl/methods.c"
    for name in ("DTLS_method", "DTLS_server_method", "DTLS_client_method"):
        p.regex(rel, r"^IMPLEMENT_dtls1_meth_func\(DTLS_ANY_VERSION, 0, 0,\n    " + name +
                r",\n.*?DTLSv1_2_enc_data\)\n",
                lambda m: "#ifndef OPENSSL_NO_DTLS\n" + m.group(0) + "#else\n"
                "const SSL_METHOD *" + name + "(void)\n{\n    return NULL;\n}\n#endif\n",
                label=name, flags=re.M | re.S)
    p.edit("ssl/statem/statem_lib.c", "DTLS_method()->version", "DTLS_ANY_VERSION")


def config(p):
    p.edit("ssl/ssl_lib.c", "    if (!ssl_ctx_system_config(ret)) {\n"
           "        ERR_raise(ERR_LIB_SSL, SSL_R_ERROR_IN_SYSTEM_DEFAULT_CONFIG);\n"
           "        goto err;\n    }\n",
           NOTE + "#ifndef OPENSSL_NO_AUTOLOAD_CONFIG\n"
           "    if (!ssl_ctx_system_config(ret)) {\n"
           "        ERR_raise(ERR_LIB_SSL, SSL_R_ERROR_IN_SYSTEM_DEFAULT_CONFIG);\n"
           "        goto err;\n    }\n#endif\n")


def pbe(p):
    # FFmpeg gives no password for a key, and there is no console to ask one:
    # an encrypted key stops at "problems getting password", before any of
    # these can derive a cipher key from it.
    p.regex("crypto/evp/evp_pbe.c",
            r"^(static const EVP_PBE_CTL builtin_pbe\[\] = \{\n).*?^\};\n",
            lambda m: NOTE + m.group(1) + "    { EVP_PBE_TYPE_PRF, NID_hmacWithSHA1, -1, NID_sha1, 0 },\n};\n",
            label="builtin_pbe", flags=re.M | re.S)


def store(p):
    p.regex("crypto/x509/x509_d2.c",
            r"^    lookup = X509_STORE_add_lookup\(ctx, X509_LOOKUP_store\(\)\);\n.*?"
            r"^    X509_LOOKUP_add_store_ex\(lookup, NULL, libctx, propq\);\n",
            "    " + NOTE, label="default store", flags=re.M | re.S)
    p.regex("providers/stores.inc", r'^STORE\("file"[^\n]*\n', "", label="file store", flags=re.M)


def apply(p):
    if p.marked("ssl/ssl_local.h"):
        print("Already patched")
        return
    for step in (provider_tables, coders, no_dtls, dtls_methods, extensions,
                 store, config, pbe):
        step(p)


anchor.main(apply, NAME, marker=MARKER, usage="<openssl-source-dir>")
