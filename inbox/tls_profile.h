/* Smallest BearSSL client that GitHub accepts (to be confirmed by hosttest): TLS 1.2 only, ECDHE on P-256,
   ChaCha20-Poly1305, SHA-256. The server certificate is decoded only to obtain its key: NO chain validation,
   so this is no stronger against an active attacker than the plain HTTP the box uses today. */
#include "bearssl.h"
struct tls { br_ssl_client_context cc; br_x509_decoder_context dc; const br_x509_class *xv; br_sslio_context io;
             unsigned char iobuf[BR_SSL_BUFSIZE_BIDI]; };
static void xs(const br_x509_class **c, const char *n) { struct tls *t = (struct tls *)((char *)c - offsetof(struct tls, xv)); (void)n; br_x509_decoder_init(&t->dc, 0, 0); t->dc.pkey.key_type = 0; }
static void xa(const br_x509_class **c, uint32_t l) { (void)c; (void)l; }
static void xp(const br_x509_class **c, const unsigned char *b, size_t l) { struct tls *t = (struct tls *)((char *)c - offsetof(struct tls, xv)); if (!t->dc.decoded) br_x509_decoder_push(&t->dc, b, l); }
static void xe(const br_x509_class **c) { (void)c; }
static unsigned xc(const br_x509_class **c) { struct tls *t = (struct tls *)((char *)c - offsetof(struct tls, xv)); return br_x509_decoder_get_pkey(&t->dc) ? 0 : BR_ERR_X509_BAD_SERVER_NAME; }
static const br_x509_pkey *xk(const br_x509_class *const *c, unsigned *u) { struct tls *t = (struct tls *)((char *)c - offsetof(struct tls, xv)); if (u) *u = BR_KEYTYPE_KEYX | BR_KEYTYPE_SIGN; return br_x509_decoder_get_pkey(&t->dc); }
static const br_x509_class tls_x509 = { sizeof(br_x509_class *), xs, xa, xp, xe, xc, xk };
static void tls_setup(struct tls *t, const char *host, const void *seed, size_t seedlen,
                      int (*rd)(void *, unsigned char *, size_t), int (*wr)(void *, const unsigned char *, size_t), void *sock) {
    static const uint16_t suites[] = { BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256 };
    br_ssl_client_zero(&t->cc);
    br_ssl_engine_set_versions(&t->cc.eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_prf_sha256(&t->cc.eng, &br_tls12_sha256_prf);
    br_ssl_engine_set_hash(&t->cc.eng, br_sha256_ID, &br_sha256_vtable);
    br_ssl_engine_set_suites(&t->cc.eng, suites, 2);
    br_ssl_engine_set_rsavrfy(&t->cc.eng, &br_rsa_i31_pkcs1_vrfy);
    br_ssl_engine_set_ec(&t->cc.eng, &br_ec_p256_m31);
    br_ssl_engine_set_ecdsa(&t->cc.eng, &br_ecdsa_i31_vrfy_asn1);
    br_ssl_engine_set_chapol(&t->cc.eng, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);
    br_ssl_engine_set_chacha20(&t->cc.eng, &br_chacha20_ct_run);
    br_ssl_engine_set_poly1305(&t->cc.eng, &br_poly1305_ctmul_run);
    t->xv = &tls_x509;
    br_ssl_engine_set_x509(&t->cc.eng, &t->xv);
    br_ssl_engine_set_buffer(&t->cc.eng, t->iobuf, sizeof t->iobuf, 1);
    br_ssl_engine_inject_entropy(&t->cc.eng, seed, seedlen);
    br_ssl_client_reset(&t->cc, host, 0);
    br_sslio_init(&t->io, &t->cc.eng, rd, sock, wr, sock);
}
