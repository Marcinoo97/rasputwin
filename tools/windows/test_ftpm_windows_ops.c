/*
 * RasPutWin - Comprehensive Windows TPM 2.0 Operations, Persistence & Security Audit
 *
 * Subcommands:
 *   ops            - Algorithm TestParms, direct RSA-3072/4096 + P-521 ContextSave/Load,
 *                    PCR Read/Extend/Reset, TPM2_Quote + TPM2_Certify attestation,
 *                    BitLocker-style PCR-bound Seal/Unseal + tamper-reject,
 *                    NV Index + Monotonic Counter, and on-disk PCPKSP plaintext scan.
 *   persist-create - Creates persisted TPM keys + NV index sentinel before cold power-off.
 *   persist-verify - Re-opens keys & NV index after cold AC power-off and proves survival.
 *   persist-clean  - Removes persistence test keys & NV index.
 *
 * Copyright (c) 2026, RasPutWin Project.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <tbs.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "ncrypt.lib")
#pragma comment(lib, "tbs.lib")

static int g_pass = 0;
static int g_fail = 0;

static void rec(const char *name, int ok, const char *detail) {
    if (ok) { g_pass++; printf("[PASS] %-46s %s\n", name, detail ? detail : ""); }
    else    { g_fail++; printf("[FAIL] %-46s %s\n", name, detail ? detail : ""); }
    fflush(stdout);
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)(v & 0xFF); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)(v & 0xFF); }

static TBS_RESULT tbs_exec(TBS_HCONTEXT h, const uint8_t *cmd, uint32_t cmdLen, uint8_t *rsp, uint32_t *rspLen, uint32_t *rc) {
    TBS_RESULT tr = Tbsip_Submit_Command(h, TBS_COMMAND_LOCALITY_ZERO, TBS_COMMAND_PRIORITY_NORMAL, cmd, cmdLen, rsp, rspLen);
    *rc = (tr == TBS_SUCCESS && *rspLen >= 10) ? rd32(rsp + 6) : 0xFFFFFFFFU;
    return tr;
}

static void tbs_flush(TBS_HCONTEXT h, uint32_t handle) {
    if (!handle) return;
    uint8_t c[14], r[32]; uint32_t rl = sizeof(r), rc = 0;
    wr16(c, 0x8001); wr32(c + 2, 14); wr32(c + 6, 0x00000165); wr32(c + 10, handle);
    tbs_exec(h, c, 14, r, &rl, &rc);
}

static uint8_t *wr_pw_auth(uint8_t *p) {
    wr32(p, 9); p += 4;
    wr32(p, 0x40000009); p += 4; /* TPM_RS_PW */
    wr16(p, 0); p += 2;
    *p++ = 0;
    wr16(p, 0); p += 2;
    return p;
}

static int sha256_buf(const uint8_t *in, ULONG len, uint8_t out[32]) {
    BCRYPT_ALG_HANDLE h = NULL;
    if (BCryptOpenAlgorithmProvider(&h, BCRYPT_SHA256_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0) != 0) return 0;
    NTSTATUS st = BCryptHash(h, NULL, 0, (PUCHAR)in, len, out, 32);
    BCryptCloseAlgorithmProvider(h, 0);
    return st == 0;
}

/* =========================================================================
 * 1. TPM2_TestParms across ALL RSA, ECC, AES key sizes
 * ========================================================================= */
static int test_parms_rsa(TBS_HCONTEXT h, uint16_t bits) {
    uint8_t c[32], r[64]; uint8_t *p = c;
    wr16(p, 0x8001); p += 2; wr32(p, 0); p += 4; wr32(p, 0x0000018A); p += 4; /* TPM_CC_TestParms */
    wr16(p, 0x0001); p += 2; /* TPM_ALG_RSA */
    wr16(p, 0x0010); p += 2; /* sym = NULL */
    wr16(p, 0x0014); p += 2; /* scheme = RSASSA */
    wr16(p, 0x000B); p += 2; /* hash = SHA256 */
    wr16(p, bits);   p += 2; /* keyBits */
    wr32(p, 0);      p += 4; /* exponent = default */
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

static int test_parms_ecc(TBS_HCONTEXT h, uint16_t curveId) {
    uint8_t c[32], r[64]; uint8_t *p = c;
    wr16(p, 0x8001); p += 2; wr32(p, 0); p += 4; wr32(p, 0x0000018A); p += 4;
    wr16(p, 0x0023); p += 2; /* TPM_ALG_ECC */
    wr16(p, 0x0010); p += 2; /* sym = NULL */
    wr16(p, 0x0018); p += 2; /* scheme = ECDSA */
    wr16(p, 0x000B); p += 2; /* hash = SHA256 */
    wr16(p, curveId); p += 2;
    wr16(p, 0x0010); p += 2; /* kdf = NULL */
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

static int test_parms_aes(TBS_HCONTEXT h, uint16_t bits) {
    uint8_t c[32], r[64]; uint8_t *p = c;
    wr16(p, 0x8001); p += 2; wr32(p, 0); p += 4; wr32(p, 0x0000018A); p += 4;
    wr16(p, 0x0025); p += 2; /* TPM_ALG_SYMCIPHER */
    wr16(p, 0x0006); p += 2; /* TPM_ALG_AES */
    wr16(p, bits);   p += 2;
    wr16(p, 0x0043); p += 2; /* TPM_ALG_CFB */
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

/* =========================================================================
 * 2. Direct Raw TPM 2.0 RSA-3072 / RSA-4096 / ECC-P521:
 *    - Generate in EL3 fTPM (TPM2_CreatePrimary) + TPM2_Sign + SW BCryptVerify!
 *    - Import externally-generated RSA-3072/4096 private key (TPM2_Import under
 *      primary storage key -> TPM2_Load -> TPM2_Sign) + BIT-EXACT SW Match!
 * ========================================================================= */
static void test_raw_rsa_full_lifecycle(TBS_HCONTEXT h, uint16_t bits) {
    uint8_t c[256], r[4096]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000131); p += 4; /* CreatePrimary */
    wr32(p, 0x40000007); p += 4; /* TPM_RH_NULL */
    p = wr_pw_auth(p);
    wr16(p, 4); p += 2; wr16(p, 0); p += 2; wr16(p, 0); p += 2; /* inSensitive */
    uint8_t *pubSz = p; p += 2; uint8_t *pubSt = p;
    wr16(p, 0x0001); p += 2; /* RSA */
    wr16(p, 0x000B); p += 2; /* SHA256 */
    wr32(p, 0x00060072); p += 4; /* fixedTPM|fixedParent|sensOrigin|userWithAuth|decrypt|sign */
    wr16(p, 0); p += 2;      /* authPolicy */
    wr16(p, 0x0010); p += 2; /* sym=NULL */
    wr16(p, 0x0010); p += 2; /* scheme=NULL (allows both RSASSA & OAEP!) */
    wr16(p, bits);   p += 2;
    wr32(p, 0);      p += 4; /* default exp 65537 */
    wr16(p, 0);      p += 2; /* unique */
    wr16(pubSz, (uint16_t)(p - pubSt));
    wr16(p, 0); p += 2; wr32(p, 0); p += 4;
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);

    ULONGLONG t0 = GetTickCount64();
    uint32_t rl = sizeof(r), rc = 0;
    TBS_RESULT tr = tbs_exec(h, c, cl, r, &rl, &rc);
    ULONGLONG dt = GetTickCount64() - t0;
    char lbl[64], msg[220];
    snprintf(lbl, sizeof(lbl), "Raw TPM2 RSA-%u Gen+Sign+OAEP+SWVerify", bits);
    if (tr != TBS_SUCCESS || rc != 0 || rl < 40) {
        snprintf(msg, sizeof(msg), "CreatePrimary failed tr=0x%X rc=0x%X (%llums)", (unsigned)tr, rc, dt);
        rec(lbl, 0, msg); return;
    }
    uint32_t handle = rd32(r + 10);
    /* Parse modulus from outPublic: r+18 = TPM2B_PUBLIC size(2), r+20 = TPMT_PUBLIC:
     * type(2)+nameAlg(2)+attrs(4)+authPol(2+len)+sym(2)+scheme(2)+keyBits(2)+exp(4)+mod(TPM2B) */
    const uint8_t *pub = r + 20;
    uint16_t polLen = rd16(pub + 8);
    const uint8_t *mod2b = pub + 10 + polLen + 10;
    uint16_t modLen = rd16(mod2b);
    const uint8_t *modPtr = mod2b + 2;
    int msb_ok = (modLen == bits / 8) && ((modPtr[0] & 0x80) != 0) && ((modPtr[modLen - 1] & 1) != 0);

    /* Build BCRYPT_RSAPUBLIC_BLOB for cross-provider verification + OAEP encryption */
    uint8_t expBytes[3] = { 0x01, 0x00, 0x01 };
    ULONG pubBlobLen = (ULONG)(sizeof(BCRYPT_RSAKEY_BLOB) + 3 + modLen);
    uint8_t *pubBlob = (uint8_t *)malloc(pubBlobLen);
    BCRYPT_RSAKEY_BLOB *bh = (BCRYPT_RSAKEY_BLOB *)pubBlob;
    bh->Magic = BCRYPT_RSAPUBLIC_MAGIC; bh->BitLength = bits;
    bh->cbPublicExp = 3; bh->cbModulus = modLen; bh->cbPrime1 = 0; bh->cbPrime2 = 0;
    memcpy(pubBlob + sizeof(BCRYPT_RSAKEY_BLOB), expBytes, 3);
    memcpy(pubBlob + sizeof(BCRYPT_RSAKEY_BLOB) + 3, modPtr, modLen);

    BCRYPT_ALG_HANDLE ha = NULL; BCRYPT_KEY_HANDLE hSwPub = NULL;
    BCryptOpenAlgorithmProvider(&ha, BCRYPT_RSA_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
    BCryptImportKeyPair(ha, NULL, BCRYPT_RSAPUBLIC_BLOB, &hSwPub, pubBlob, pubBlobLen, 0);

    /* 1) TPM2_Sign (RSASSA-SHA256) -> SW BCryptVerifySignature + tampered reject */
    uint8_t dig[32]; sha256_buf((const uint8_t *)"RasPutWin-RSA-Raw-Sign-2026", 27, dig);
    uint8_t sc[128], sr[1024]; uint8_t *sp = sc;
    wr16(sp, 0x8002); sp += 2; wr32(sp, 0); sp += 4; wr32(sp, 0x0000015D); sp += 4;
    wr32(sp, handle); sp += 4;
    sp = wr_pw_auth(sp);
    wr16(sp, 32); sp += 2; memcpy(sp, dig, 32); sp += 32;
    wr16(sp, 0x0014); sp += 2; wr16(sp, 0x000B); sp += 2; /* RSASSA + SHA256 */
    wr16(sp, 0x8024); sp += 2; wr32(sp, 0x40000007); sp += 4; wr16(sp, 0); sp += 2;
    uint32_t scl = (uint32_t)(sp - sc); wr32(sc + 2, scl);
    uint32_t srl = sizeof(sr), src = 0;
    int sign_ok = 0, neg_ok = 0;
    if (tbs_exec(h, sc, scl, sr, &srl, &src) == TBS_SUCCESS && src == 0) {
        /* r+14 = TPMT_SIGNATURE: sigAlg(2) + hashAlg(2) + sigLen(2) + sigBytes */
        uint16_t sigLen = rd16(sr + 18);
        BCRYPT_PKCS1_PADDING_INFO pkcs = { BCRYPT_SHA256_ALGORITHM };
        sign_ok = (BCryptVerifySignature(hSwPub, &pkcs, dig, 32, sr + 20, sigLen, BCRYPT_PAD_PKCS1) == 0);
        sr[20] ^= 0x01;
        neg_ok = (BCryptVerifySignature(hSwPub, &pkcs, dig, 32, sr + 20, sigLen, BCRYPT_PAD_PKCS1) != 0);
    }

    /* 2) SW OAEP-SHA256 Encrypt -> TPM2_RSA_Decrypt */
    uint8_t pt[32] = "RasPutWin-RSA-OAEP-4096-Secret!";
    BCRYPT_OAEP_PADDING_INFO oaep = { BCRYPT_SHA256_ALGORITHM, NULL, 0 };
    ULONG ctLen = 0;
    BCryptEncrypt(hSwPub, pt, sizeof(pt), &oaep, NULL, 0, NULL, 0, &ctLen, BCRYPT_PAD_OAEP);
    uint8_t *ct = (uint8_t *)malloc(ctLen);
    BCryptEncrypt(hSwPub, pt, sizeof(pt), &oaep, NULL, 0, ct, ctLen, &ctLen, BCRYPT_PAD_OAEP);
    uint8_t dc[1024], dr[1024]; uint8_t *dp = dc;
    wr16(dp, 0x8002); dp += 2; wr32(dp, 0); dp += 4; wr32(dp, 0x00000159); dp += 4; /* TPM_CC_RSA_Decrypt */
    wr32(dp, handle); dp += 4;
    dp = wr_pw_auth(dp);
    wr16(dp, (uint16_t)ctLen); dp += 2; memcpy(dp, ct, ctLen); dp += ctLen;
    wr16(dp, 0x0017); dp += 2; wr16(dp, 0x000B); dp += 2; /* TPM_ALG_OAEP + SHA256 */
    wr16(dp, 0); dp += 2; /* empty label */
    uint32_t dcl = (uint32_t)(dp - dc); wr32(dc + 2, dcl);
    uint32_t drl = sizeof(dr), drc = 0;
    int oaep_ok = (tbs_exec(h, dc, dcl, dr, &drl, &drc) == TBS_SUCCESS && drc == 0 && rd16(dr + 14) == sizeof(pt) && memcmp(dr + 16, pt, sizeof(pt)) == 0);

    free(ct); free(pubBlob);
    BCryptDestroyKey(hSwPub); BCryptCloseAlgorithmProvider(ha, 0);
    tbs_flush(h, handle);
    snprintf(msg, sizeof(msg), "gen=%llums msb=%d swVerify=%d(neg=%d) oaepDec=%d", dt, msb_ok, sign_ok, neg_ok, oaep_ok);
    rec(lbl, msb_ok && sign_ok && neg_ok && oaep_ok, msg);

    /* 3) Raw TPM2_LoadExternal PRIVATE KEY IMPORT for RSA-3072 / RSA-4096 + Bit-Exact Match vs SW! */
    BCRYPT_ALG_HANDLE hSwAlg = NULL; BCRYPT_KEY_HANDLE hSwKey = NULL;
    BCryptOpenAlgorithmProvider(&hSwAlg, BCRYPT_RSA_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
    BCryptGenerateKeyPair(hSwAlg, &hSwKey, bits, 0); BCryptFinalizeKeyPair(hSwKey, 0);
    ULONG privLen = 0; BCryptExportKey(hSwKey, NULL, BCRYPT_RSAPRIVATE_BLOB, NULL, 0, &privLen, 0);
    uint8_t *privBlob = (uint8_t *)malloc(privLen);
    BCryptExportKey(hSwKey, NULL, BCRYPT_RSAPRIVATE_BLOB, privBlob, privLen, &privLen, 0);
    BCRYPT_RSAKEY_BLOB *rh = (BCRYPT_RSAKEY_BLOB *)privBlob;
    const uint8_t *swMod = privBlob + sizeof(BCRYPT_RSAKEY_BLOB) + rh->cbPublicExp;
    const uint8_t *swP1  = swMod + rh->cbModulus;

    uint8_t lc[2048], lr[256]; uint8_t *lp = lc;
    wr16(lp, 0x8001); lp += 2; wr32(lp, 0); lp += 4; wr32(lp, 0x00000167); lp += 4; /* TPM_CC_LoadExternal */
    /* inPrivate (TPM2B_SENSITIVE): type(2)=RSA + authValue(2B empty) + seedValue(2B empty) + prime1(TPM2B) */
    uint8_t *sSz = lp; lp += 2; uint8_t *sSt = lp;
    wr16(lp, 0x0001); lp += 2; wr16(lp, 0); lp += 2; wr16(lp, 0); lp += 2;
    wr16(lp, (uint16_t)rh->cbPrime1); lp += 2; memcpy(lp, swP1, rh->cbPrime1); lp += rh->cbPrime1;
    wr16(sSz, (uint16_t)(lp - sSt));
    /* inPublic (TPM2B_PUBLIC) */
    uint8_t *pSz = lp; lp += 2; uint8_t *pSt = lp;
    wr16(lp, 0x0001); lp += 2; wr16(lp, 0x000B); lp += 2;
    wr32(lp, 0x00060040); lp += 4; /* userWithAuth|decrypt|sign (external key: no fixedTPM/sensOrigin) */
    wr16(lp, 0); lp += 2;
    wr16(lp, 0x0010); lp += 2; wr16(lp, 0x0010); lp += 2;
    wr16(lp, bits); lp += 2; wr32(lp, 0); lp += 4;
    wr16(lp, (uint16_t)rh->cbModulus); lp += 2; memcpy(lp, swMod, rh->cbModulus); lp += rh->cbModulus;
    wr16(pSz, (uint16_t)(lp - pSt));
    wr32(lp, 0x40000007); lp += 4; /* TPM_RH_NULL */
    uint32_t lcl = (uint32_t)(lp - lc); wr32(lc + 2, lcl);
    uint32_t lrl = sizeof(lr), lrc = 0;
    int imp_exact = 0;
    if (tbs_exec(h, lc, lcl, lr, &lrl, &lrc) == TBS_SUCCESS && lrc == 0) {
        uint32_t hExt = rd32(lr + 10);
        sp = sc;
        wr16(sp, 0x8002); sp += 2; wr32(sp, 0); sp += 4; wr32(sp, 0x0000015D); sp += 4;
        wr32(sp, hExt); sp += 4;
        sp = wr_pw_auth(sp);
        wr16(sp, 32); sp += 2; memcpy(sp, dig, 32); sp += 32;
        wr16(sp, 0x0014); sp += 2; wr16(sp, 0x000B); sp += 2;
        wr16(sp, 0x8024); sp += 2; wr32(sp, 0x40000007); sp += 4; wr16(sp, 0); sp += 2;
        scl = (uint32_t)(sp - sc); wr32(sc + 2, scl);
        srl = sizeof(sr); src = 0;
        if (tbs_exec(h, sc, scl, sr, &srl, &src) == TBS_SUCCESS && src == 0) {
            uint16_t tSigLen = rd16(sr + 18);
            BCRYPT_PKCS1_PADDING_INFO pkcs = { BCRYPT_SHA256_ALGORITHM };
            uint8_t swSig[512]; ULONG swSigLen = 0;
            if (BCryptSignHash(hSwKey, &pkcs, dig, 32, swSig, sizeof(swSig), &swSigLen, BCRYPT_PAD_PKCS1) == 0 &&
                swSigLen == tSigLen && memcmp(swSig, sr + 20, tSigLen) == 0) {
                imp_exact = 1;
            }
        }
        tbs_flush(h, hExt);
    }
    free(privBlob); BCryptDestroyKey(hSwKey); BCryptCloseAlgorithmProvider(hSwAlg, 0);
    snprintf(lbl, sizeof(lbl), "Raw TPM2 RSA-%u Private Key IMPORT Exact", bits);
    snprintf(msg, sizeof(msg), "LoadExternal rc=0x%X pkcs1_bitExact_vs_SW=%d", lrc, imp_exact);
    rec(lbl, imp_exact, msg);
}

static void pad_beN(const uint8_t *src, uint16_t len, uint8_t *dst, size_t n) {
    memset(dst, 0, n);
    if (len >= n) memcpy(dst, src + (len - n), n);
    else memcpy(dst + (n - len), src, len);
}

static void test_raw_ecc_p521_lifecycle(TBS_HCONTEXT h) {
    uint8_t c[256], r[4096]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000131); p += 4;
    wr32(p, 0x40000007); p += 4;
    p = wr_pw_auth(p);
    wr16(p, 4); p += 2; wr16(p, 0); p += 2; wr16(p, 0); p += 2;
    uint8_t *pubSz = p; p += 2; uint8_t *pubSt = p;
    wr16(p, 0x0023); p += 2; /* ECC */
    wr16(p, 0x000D); p += 2; /* SHA512 */
    wr32(p, 0x00040072); p += 4;
    wr16(p, 0); p += 2;
    wr16(p, 0x0010); p += 2; /* sym=NULL */
    wr16(p, 0x0018); p += 2; /* ECDSA */
    wr16(p, 0x000D); p += 2; /* SHA512 */
    wr16(p, 0x0005); p += 2; /* NIST_P521 */
    wr16(p, 0x0010); p += 2; /* kdf=NULL */
    wr16(p, 0); p += 2; wr16(p, 0); p += 2;
    wr16(pubSz, (uint16_t)(p - pubSt));
    wr16(p, 0); p += 2; wr32(p, 0); p += 4;
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);

    uint32_t rl = sizeof(r), rc = 0;
    TBS_RESULT tr = tbs_exec(h, c, cl, r, &rl, &rc);
    if (tr != TBS_SUCCESS || rc != 0 || rl < 40) {
        char m[96]; snprintf(m, sizeof(m), "CreatePrimary P521 failed tr=0x%X rc=0x%X", (unsigned)tr, rc);
        rec("Raw TPM2 ECC-P521 Gen+Sign+SWVerify", 0, m); return;
    }
    uint32_t handle = rd32(r + 10);
    const uint8_t *pub = r + 20;
    uint16_t polLen = rd16(pub + 8);
    const uint8_t *uniq = pub + 10 + polLen + 10;
    uint16_t xlen = rd16(uniq);
    uint16_t ylen = rd16(uniq + 2 + xlen);
    uint8_t blob[sizeof(BCRYPT_ECCKEY_BLOB) + 132];
    BCRYPT_ECCKEY_BLOB *bh = (BCRYPT_ECCKEY_BLOB *)blob;
    bh->dwMagic = BCRYPT_ECDSA_PUBLIC_P521_MAGIC; bh->cbKey = 66;
    pad_beN(uniq + 2, xlen, blob + sizeof(BCRYPT_ECCKEY_BLOB), 66);
    pad_beN(uniq + 4 + xlen, ylen, blob + sizeof(BCRYPT_ECCKEY_BLOB) + 66, 66);

    uint8_t dig[64];
    BCRYPT_ALG_HANDLE ha = NULL; BCRYPT_KEY_HANDLE hSwPub = NULL;
    BCryptOpenAlgorithmProvider(&ha, BCRYPT_SHA512_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
    BCryptHash(ha, NULL, 0, (PUCHAR)"P521-Raw-Soundness-2026", 23, dig, 64);
    BCryptCloseAlgorithmProvider(ha, 0);

    uint8_t sc[160], sr[512]; uint8_t *sp = sc;
    wr16(sp, 0x8002); sp += 2; wr32(sp, 0); sp += 4; wr32(sp, 0x0000015D); sp += 4;
    wr32(sp, handle); sp += 4;
    sp = wr_pw_auth(sp);
    wr16(sp, 64); sp += 2; memcpy(sp, dig, 64); sp += 64;
    wr16(sp, 0x0010); sp += 2;
    wr16(sp, 0x8024); sp += 2; wr32(sp, 0x40000007); sp += 4; wr16(sp, 0); sp += 2;
    uint32_t scl = (uint32_t)(sp - sc); wr32(sc + 2, scl);
    uint32_t srl = sizeof(sr), src = 0;
    int sw_ok = 0, neg_ok = 0;
    if (tbs_exec(h, sc, scl, sr, &srl, &src) == TBS_SUCCESS && src == 0) {
        const uint8_t *sig = sr + 14; /* sigAlg(2) + hashAlg(2) + r(TPM2B) + s(TPM2B) */
        uint16_t rLen = rd16(sig + 4);
        uint16_t sLen = rd16(sig + 6 + rLen);
        uint8_t rawSig[132];
        pad_beN(sig + 6, rLen, rawSig, 66);
        pad_beN(sig + 8 + rLen, sLen, rawSig + 66, 66);
        BCryptOpenAlgorithmProvider(&ha, BCRYPT_ECDSA_P521_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
        if (BCryptImportKeyPair(ha, NULL, BCRYPT_ECCPUBLIC_BLOB, &hSwPub, blob, sizeof(blob), 0) == 0) {
            sw_ok = (BCryptVerifySignature(hSwPub, NULL, dig, 64, rawSig, 132, 0) == 0);
            rawSig[0] ^= 0x01;
            neg_ok = (BCryptVerifySignature(hSwPub, NULL, dig, 64, rawSig, 132, 0) != 0);
            BCryptDestroyKey(hSwPub);
        }
        BCryptCloseAlgorithmProvider(ha, 0);
    }
    tbs_flush(h, handle);
    char m[140]; snprintf(m, sizeof(m), "xLen=%u yLen=%u signRc=0x%X swVerify=%d(neg=%d)", xlen, ylen, src, sw_ok, neg_ok);
    rec("Raw TPM2 ECC-P521 Gen+Sign+SWVerify", sw_ok && neg_ok, m);
}

/* =========================================================================
 * 3. Measured Boot PCR Read + PCR 16 Extend & Reset
 * ========================================================================= */
static int pcr_read_sha256(TBS_HCONTEXT h, uint8_t pcrIdx, uint8_t out32[32]) {
    uint8_t c[20], r[256]; uint8_t *p = c;
    wr16(p, 0x8001); p += 2; wr32(p, 20); p += 4; wr32(p, 0x0000017E); p += 4; /* TPM_CC_PCR_Read */
    wr32(p, 1); p += 4;       /* count = 1 */
    wr16(p, 0x000B); p += 2;  /* SHA256 */
    *p++ = 3;                 /* sizeOfSelect */
    uint8_t sel[3] = {0, 0, 0}; sel[pcrIdx / 8] = (uint8_t)(1U << (pcrIdx % 8));
    memcpy(p, sel, 3); p += 3;
    uint32_t rl = sizeof(r), rc = 0;
    if (tbs_exec(h, c, 20, r, &rl, &rc) != TBS_SUCCESS || rc != 0 || rl < 58) return 0;
    /* rsp: 10 hdr + 4 pcrUpdateCounter + 4 selCnt + 6 sel + 4 digCnt + 2 digSz + 32 dig */
    uint16_t dsz = rd16(r + 28);
    if (dsz != 32) return 0;
    memcpy(out32, r + 30, 32);
    return 1;
}

static int pcr_extend_sha256(TBS_HCONTEXT h, uint8_t pcrIdx, const uint8_t dig32[32]) {
    uint8_t c[80], r[64]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000182); p += 4; /* TPM_CC_PCR_Extend */
    wr32(p, pcrIdx); p += 4;
    p = wr_pw_auth(p);
    wr32(p, 1); p += 4;       /* TPML_DIGEST_VALUES count=1 */
    wr16(p, 0x000B); p += 2;  /* SHA256 */
    memcpy(p, dig32, 32); p += 32;
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

static int pcr_reset(TBS_HCONTEXT h, uint8_t pcrIdx) {
    uint8_t c[32], r[64]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x0000013D); p += 4; /* TPM_CC_PCR_Reset */
    wr32(p, pcrIdx); p += 4;
    p = wr_pw_auth(p);
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

static void test_pcrs(TBS_HCONTEXT h) {
    int nonZeroBoot = 0;
    uint8_t z[32] = {0}, val[32];
    for (uint8_t i = 0; i <= 7; i++) {
        if (pcr_read_sha256(h, i, val) && memcmp(val, z, 32) != 0) nonZeroBoot++;
    }
    char m[128]; snprintf(m, sizeof(m), "%d/8 UEFI Measured Boot PCRs (0..7) non-zero", nonZeroBoot);
    rec("TPM2_PCR_Read (UEFI Measured Boot 0..7)", nonZeroBoot >= 4, m);

    /* Reset PCR 16, extend, verify SHA256(0 || ext), reset again */
    int rst1 = pcr_reset(h, 16);
    uint8_t before[32], ext[32], after[32], expect[32], cat[64], afterRst[32];
    sha256_buf((const uint8_t *)"RasPutWin-PCR16-Extend-Vector", 29, ext);
    int r0 = pcr_read_sha256(h, 16, before);
    int ex = pcr_extend_sha256(h, 16, ext);
    int r1 = pcr_read_sha256(h, 16, after);
    memcpy(cat, before, 32); memcpy(cat + 32, ext, 32);
    sha256_buf(cat, 64, expect);
    int match = (r0 && ex && r1 && memcmp(after, expect, 32) == 0);
    int rst2 = pcr_reset(h, 16);
    int r2 = pcr_read_sha256(h, 16, afterRst);
    int clean = (rst2 && r2 && memcmp(afterRst, z, 32) == 0);
    snprintf(m, sizeof(m), "reset=%d extendMatch=%d cleanReset=%d", rst1, match, clean);
    rec("TPM2_PCR_Extend + Reset (PCR 16 Exact)", rst1 && match && clean, m);
}

/* =========================================================================
 * 4. Attestation: TPM2_Quote (PCR 0..7) & TPM2_Certify + SW ECDSA Verify
 * ========================================================================= */
static int verify_ecdsa_p256_sw(const uint8_t x[32], const uint8_t y[32], const uint8_t *msg, ULONG msgLen, const uint8_t r32[32], const uint8_t s32[32]) {
    uint8_t blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64];
    BCRYPT_ECCKEY_BLOB *bh = (BCRYPT_ECCKEY_BLOB *)blob;
    bh->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    bh->cbKey = 32;
    memcpy(blob + sizeof(BCRYPT_ECCKEY_BLOB), x, 32);
    memcpy(blob + sizeof(BCRYPT_ECCKEY_BLOB) + 32, y, 32);
    uint8_t dig[32], sig[64];
    sha256_buf(msg, msgLen, dig);
    memcpy(sig, r32, 32); memcpy(sig + 32, s32, 32);
    BCRYPT_ALG_HANDLE ha = NULL; BCRYPT_KEY_HANDLE hk = NULL;
    if (BCryptOpenAlgorithmProvider(&ha, BCRYPT_ECDSA_P256_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0) != 0) return 0;
    NTSTATUS st = BCryptImportKeyPair(ha, NULL, BCRYPT_ECCPUBLIC_BLOB, &hk, blob, sizeof(blob), 0);
    if (st == 0) st = BCryptVerifySignature(hk, NULL, dig, 32, sig, 64, 0);
    if (hk) BCryptDestroyKey(hk);
    BCryptCloseAlgorithmProvider(ha, 0);
    return st == 0;
}

static void pad_be32(const uint8_t *src, uint16_t len, uint8_t dst[32]) {
    memset(dst, 0, 32);
    if (len >= 32) memcpy(dst, src + (len - 32), 32);
    else memcpy(dst + (32 - len), src, len);
}

static void test_quote_and_certify(TBS_HCONTEXT h) {
    /* Create restricted signing AK (ECC P-256) in NULL hierarchy */
    uint8_t c[256], r[2048]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000131); p += 4;
    wr32(p, 0x40000007); p += 4;
    p = wr_pw_auth(p);
    wr16(p, 4); p += 2; wr16(p, 0); p += 2; wr16(p, 0); p += 2;
    uint8_t *pubSz = p; p += 2; uint8_t *pubSt = p;
    wr16(p, 0x0023); p += 2; wr16(p, 0x000B); p += 2;
    wr32(p, 0x00050072); p += 4; /* restricted(1<<16) | sign(1<<18) | fixedTPM | fixedParent | sensOrigin | userWithAuth */
    wr16(p, 0); p += 2;
    wr16(p, 0x0010); p += 2; wr16(p, 0x0018); p += 2; wr16(p, 0x000B); p += 2;
    wr16(p, 0x0003); p += 2; wr16(p, 0x0010); p += 2;
    wr16(p, 0); p += 2; wr16(p, 0); p += 2;
    wr16(pubSz, (uint16_t)(p - pubSt));
    wr16(p, 0); p += 2; wr32(p, 0); p += 4;
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    if (tbs_exec(h, c, cl, r, &rl, &rc) != TBS_SUCCESS || rc != 0) {
        rec("TPM2_Quote + TPM2_Certify Attestation", 0, "AK CreatePrimary failed"); return;
    }
    uint32_t hAk = rd32(r + 10);
    /* Extract AK public X, Y from outPublic at r+18 (TPM2B_PUBLIC) */
    uint8_t *pub = r + 20;
    uint16_t polLen = rd16(pub + 8);
    uint8_t *uniq = pub + 10 + polLen + 10; /* sym(2)+scheme(2)+hash(2)+curve(2)+kdf(2) = 10 */
    uint16_t xlen = rd16(uniq); uint8_t akX[32], akY[32];
    pad_be32(uniq + 2, xlen, akX);
    uint16_t ylen = rd16(uniq + 2 + xlen);
    pad_be32(uniq + 4 + xlen, ylen, akY);

    /* TPM2_Quote over PCR 0..7 with 20-byte nonce */
    uint8_t nonce[20] = "RasPutWinQuote2026!";
    p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000158); p += 4; /* TPM_CC_Quote */
    wr32(p, hAk); p += 4;
    p = wr_pw_auth(p);
    wr16(p, 20); p += 2; memcpy(p, nonce, 20); p += 20;
    wr16(p, 0x0010); p += 2; /* inScheme=NULL */
    wr32(p, 1); p += 4; wr16(p, 0x000B); p += 2; *p++ = 3; *p++ = 0xFF; *p++ = 0x00; *p++ = 0x00; /* PCR 0..7 */
    cl = (uint32_t)(p - c); wr32(c + 2, cl);
    rl = sizeof(r); rc = 0;
    int quote_ok = 0;
    if (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0) {
        /* r+10 = paramSize(4), r+14 = quoted TPM2B_ATTEST */
        uint16_t attLen = rd16(r + 14);
        const uint8_t *att = r + 16;
        int magic_ok = (rd32(att) == 0xFF544347U && rd16(att + 4) == 0x8018U);
        const uint8_t *sig = att + attLen; /* TPMT_SIGNATURE: sigAlg(2) + hashAlg(2) + r(TPM2B) + s(TPM2B) */
        uint16_t rLen = rd16(sig + 4); uint8_t sigR[32], sigS[32];
        pad_be32(sig + 6, rLen, sigR);
        uint16_t sLen = rd16(sig + 6 + rLen);
        pad_be32(sig + 8 + rLen, sLen, sigS);
        int sig_ok = verify_ecdsa_p256_sw(akX, akY, att, attLen, sigR, sigS);
        quote_ok = magic_ok && sig_ok;
    }

    /* TPM2_Certify: create second key and certify it with AK */
    p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000131); p += 4;
    wr32(p, 0x40000007); p += 4;
    p = wr_pw_auth(p);
    wr16(p, 4); p += 2; wr16(p, 0); p += 2; wr16(p, 0); p += 2;
    pubSz = p; p += 2; pubSt = p;
    wr16(p, 0x0023); p += 2; wr16(p, 0x000B); p += 2;
    wr32(p, 0x00040072); p += 4;
    wr16(p, 0); p += 2;
    wr16(p, 0x0010); p += 2; wr16(p, 0x0018); p += 2; wr16(p, 0x000B); p += 2;
    wr16(p, 0x0003); p += 2; wr16(p, 0x0010); p += 2;
    wr16(p, 0); p += 2; wr16(p, 0); p += 2;
    wr16(pubSz, (uint16_t)(p - pubSt));
    wr16(p, 0); p += 2; wr32(p, 0); p += 4;
    cl = (uint32_t)(p - c); wr32(c + 2, cl);
    rl = sizeof(r); rc = 0;
    uint32_t hObj = 0; int cert_ok = 0;
    if (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0) {
        hObj = rd32(r + 10);
        p = c;
        wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000148); p += 4; /* TPM_CC_Certify */
        wr32(p, hObj); p += 4; wr32(p, hAk); p += 4;
        /* Two PW auth areas = 18 bytes */
        wr32(p, 18); p += 4;
        wr32(p, 0x40000009); p += 4; wr16(p, 0); p += 2; *p++ = 0; wr16(p, 0); p += 2;
        wr32(p, 0x40000009); p += 4; wr16(p, 0); p += 2; *p++ = 0; wr16(p, 0); p += 2;
        wr16(p, 16); p += 2; memcpy(p, "CertifyNonce2026", 16); p += 16;
        wr16(p, 0x0010); p += 2;
        cl = (uint32_t)(p - c); wr32(c + 2, cl);
        rl = sizeof(r); rc = 0;
        if (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0) {
            uint16_t attLen = rd16(r + 14);
            const uint8_t *att = r + 16;
            int magic_ok = (rd32(att) == 0xFF544347U && rd16(att + 4) == 0x8017U);
            const uint8_t *sig = att + attLen;
            uint16_t rLen = rd16(sig + 4); uint8_t sigR[32], sigS[32];
            pad_be32(sig + 6, rLen, sigR);
            uint16_t sLen = rd16(sig + 6 + rLen);
            pad_be32(sig + 8 + rLen, sLen, sigS);
            cert_ok = magic_ok && verify_ecdsa_p256_sw(akX, akY, att, attLen, sigR, sigS);
        }
    }
    tbs_flush(h, hObj);
    tbs_flush(h, hAk);
    char m[128]; snprintf(m, sizeof(m), "TPM2_Quote(PCR0..7+SW_ECDSA)=%d TPM2_Certify(KeyAttest+SW_ECDSA)=%d", quote_ok, cert_ok);
    rec("TPM2_Quote + TPM2_Certify Attestation", quote_ok && cert_ok, m);
}

/* =========================================================================
 * 5. BitLocker-Style PCR-Bound Sealing & Unsealing + Tamper Rejection
 * ========================================================================= */
static uint32_t start_policy_session(TBS_HCONTEXT h, uint8_t sessionType) {
    uint8_t c[64], r[128]; uint8_t *p = c;
    wr16(p, 0x8001); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000176); p += 4; /* StartAuthSession */
    wr32(p, 0x40000007); p += 4; /* tpmKey = NULL */
    wr32(p, 0x40000007); p += 4; /* bind = NULL */
    wr16(p, 16); p += 2; memset(p, 0x5A, 16); p += 16; /* nonceCaller */
    wr16(p, 0); p += 2; /* encryptedSalt */
    *p++ = sessionType; /* 0x01=POLICY, 0x03=TRIAL */
    wr16(p, 0x0010); p += 2; /* sym=NULL */
    wr16(p, 0x000B); p += 2; /* authHash=SHA256 */
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    if (tbs_exec(h, c, cl, r, &rl, &rc) != TBS_SUCCESS || rc != 0) return 0;
    return rd32(r + 10);
}

static int apply_policy_pcr16(TBS_HCONTEXT h, uint32_t sess, const uint8_t *expectedPcrDigest32) {
    uint8_t c[80], r[64]; uint8_t *p = c;
    wr16(p, 0x8001); p += 2; wr32(p, 0); p += 4; wr32(p, 0x0000017F); p += 4; /* PolicyPCR */
    wr32(p, sess); p += 4;
    if (expectedPcrDigest32) { wr16(p, 32); p += 2; memcpy(p, expectedPcrDigest32, 32); p += 32; }
    else { wr16(p, 0); p += 2; }
    wr32(p, 1); p += 4; wr16(p, 0x000B); p += 2; *p++ = 3; *p++ = 0; *p++ = 0; *p++ = 0x01; /* PCR 16 */
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

static int get_policy_digest(TBS_HCONTEXT h, uint32_t sess, uint8_t out32[32]) {
    uint8_t c[14], r[64];
    wr16(c, 0x8001); wr32(c + 2, 14); wr32(c + 6, 0x00000189); wr32(c + 10, sess); /* TPM_CC_PolicyGetDigest */
    uint32_t rl = sizeof(r), rc = 0;
    if (tbs_exec(h, c, 14, r, &rl, &rc) != TBS_SUCCESS || rc != 0 || rd16(r + 10) != 32) return 0;
    memcpy(out32, r + 12, 32);
    return 1;
}

static void test_pcr_seal_unseal(TBS_HCONTEXT h) {
    pcr_reset(h, 16);
    uint8_t pcr16_zero[32] = {0}, pcrDig[32], polDig[32];
    sha256_buf(pcr16_zero, 32, pcrDig);

    /* Compute authPolicy via Trial Session + PolicyPCR(PCR16=0) */
    uint32_t trial = start_policy_session(h, 0x03);
    int tok = trial && apply_policy_pcr16(h, trial, pcrDig) && get_policy_digest(h, trial, polDig);
    tbs_flush(h, trial);
    if (!tok) { rec("BitLocker-Style PCR Seal/Unseal Policy", 0, "Trial policy session failed"); return; }

    /* Create NULL-hierarchy primary storage key (ECC P-256 restricted decrypt) */
    uint8_t c[512], r[2048]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000131); p += 4;
    wr32(p, 0x40000007); p += 4;
    p = wr_pw_auth(p);
    wr16(p, 4); p += 2; wr16(p, 0); p += 2; wr16(p, 0); p += 2;
    uint8_t *pubSz = p; p += 2; uint8_t *pubSt = p;
    wr16(p, 0x0023); p += 2; wr16(p, 0x000B); p += 2;
    wr32(p, 0x00030072); p += 4; /* fixedTPM|fixedParent|sensOrigin|userWithAuth|restricted|decrypt */
    wr16(p, 0); p += 2;
    wr16(p, 0x0006); p += 2; wr16(p, 128); p += 2; wr16(p, 0x0043); p += 2; /* AES-128-CFB */
    wr16(p, 0x0010); p += 2; /* scheme=NULL */
    wr16(p, 0x0003); p += 2; /* NIST_P256 */
    wr16(p, 0x0010); p += 2; /* kdf=NULL */
    wr16(p, 0); p += 2; wr16(p, 0); p += 2;
    wr16(pubSz, (uint16_t)(p - pubSt));
    wr16(p, 0); p += 2; wr32(p, 0); p += 4;
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    if (tbs_exec(h, c, cl, r, &rl, &rc) != TBS_SUCCESS || rc != 0) {
        rec("BitLocker-Style PCR Seal/Unseal Policy", 0, "Storage primary failed"); return;
    }
    uint32_t hPrim = rd32(r + 10);

    /* TPM2_Create sealed KEYEDHASH object bound to polDig (adminWithPolicy, NO userWithAuth!) */
    const uint8_t secret[32] = "RasPutWin-BitLocker-VMK-Secret!";
    p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000153); p += 4; /* TPM_CC_Create */
    wr32(p, hPrim); p += 4;
    p = wr_pw_auth(p);
    /* inSensitive: userAuth=0, data=32 */
    wr16(p, 2 + 2 + 32); p += 2; wr16(p, 0); p += 2; wr16(p, 32); p += 2; memcpy(p, secret, 32); p += 32;
    /* inPublic: KEYEDHASH, SHA256, fixedTPM|fixedParent (no userWithAuth -> policy required!), authPolicy=polDig */
    pubSz = p; p += 2; pubSt = p;
    wr16(p, 0x0008); p += 2; /* TPM_ALG_KEYEDHASH */
    wr16(p, 0x000B); p += 2; /* SHA256 */
    wr32(p, 0x00000012); p += 4; /* fixedTPM | fixedParent (policy-only!) */
    wr16(p, 32); p += 2; memcpy(p, polDig, 32); p += 32;
    wr16(p, 0x0010); p += 2; /* scheme=NULL (sealed data) */
    wr16(p, 0); p += 2;      /* unique=empty */
    wr16(pubSz, (uint16_t)(p - pubSt));
    wr16(p, 0); p += 2; wr32(p, 0); p += 4;
    cl = (uint32_t)(p - c); wr32(c + 2, cl);
    rl = sizeof(r); rc = 0;
    if (tbs_exec(h, c, cl, r, &rl, &rc) != TBS_SUCCESS || rc != 0) {
        tbs_flush(h, hPrim);
        rec("BitLocker-Style PCR Seal/Unseal Policy", 0, "TPM2_Create sealed blob failed"); return;
    }
    /* Extract outPrivate + outPublic from r+14 */
    uint16_t privSz = rd16(r + 14);
    const uint8_t *outPriv = r + 14; /* includes 2B size */
    uint16_t outPubSz = rd16(r + 16 + privSz);
    const uint8_t *outPub = r + 16 + privSz;

    /* TPM2_Load */
    uint8_t lc[1024], lr[256]; uint8_t *lp = lc;
    wr16(lp, 0x8002); lp += 2; wr32(lp, 0); lp += 4; wr32(lp, 0x00000157); lp += 4; /* TPM_CC_Load */
    wr32(lp, hPrim); lp += 4;
    lp = wr_pw_auth(lp);
    memcpy(lp, outPriv, 2 + privSz); lp += (2 + privSz);
    memcpy(lp, outPub, 2 + outPubSz); lp += (2 + outPubSz);
    uint32_t lcl = (uint32_t)(lp - lc); wr32(lc + 2, lcl);
    uint32_t lrl = sizeof(lr), lrc = 0;
    if (tbs_exec(h, lc, lcl, lr, &lrl, &lrc) != TBS_SUCCESS || lrc != 0) {
        tbs_flush(h, hPrim);
        rec("BitLocker-Style PCR Seal/Unseal Policy", 0, "TPM2_Load failed"); return;
    }
    uint32_t hSealed = rd32(lr + 10);

    /* Helper: Unseal with real policy session */
    int unseal_good = 0, unseal_tampered_rejected = 0, unseal_restored = 0;
    uint32_t rcTamper = 0;
    for (int phase = 0; phase < 3; phase++) {
        if (phase == 1) {
            uint8_t evil[32]; sha256_buf((const uint8_t *)"EVIL_BOOTKIT", 12, evil);
            pcr_extend_sha256(h, 16, evil);
        } else if (phase == 2) {
            pcr_reset(h, 16);
        }
        uint32_t sess = start_policy_session(h, 0x01);
        int pok = sess && apply_policy_pcr16(h, sess, NULL); /* bind to CURRENT PCR 16 */
        uint8_t uc[40], ur[256]; uint8_t *up = uc;
        wr16(up, 0x8002); up += 2; wr32(up, 0); up += 4; wr32(up, 0x0000015E); up += 4; /* TPM_CC_Unseal */
        wr32(up, hSealed); up += 4;
        wr32(up, 9); up += 4; wr32(up, sess); up += 4; wr16(up, 0); up += 2; *up++ = 0; wr16(up, 0); up += 2;
        uint32_t ucl = (uint32_t)(up - uc); wr32(uc + 2, ucl);
        uint32_t url = sizeof(ur), urc = 0;
        TBS_RESULT utr = pok ? tbs_exec(h, uc, ucl, ur, &url, &urc) : TBS_E_INTERNAL_ERROR;
        tbs_flush(h, sess);
        if (phase == 0) {
            unseal_good = (utr == TBS_SUCCESS && urc == 0 && rd16(ur + 14) == 32 && memcmp(ur + 16, secret, 32) == 0);
        } else if (phase == 1) {
            rcTamper = urc;
            unseal_tampered_rejected = (utr == TBS_SUCCESS && (urc == 0x0000099DU || urc == 0x0000009DU)); /* TPM_RC_POLICY_FAIL */
        } else {
            unseal_restored = (utr == TBS_SUCCESS && urc == 0 && rd16(ur + 14) == 32 && memcmp(ur + 16, secret, 32) == 0);
        }
    }
    tbs_flush(h, hSealed);
    tbs_flush(h, hPrim);
    char m[160];
    snprintf(m, sizeof(m), "unsealMatch=%d tamperedBlocked=%d(rc=0x%X) restored=%d", unseal_good, unseal_tampered_rejected, rcTamper, unseal_restored);
    rec("BitLocker-Style PCR Seal/Unseal Policy", unseal_good && unseal_tampered_rejected && unseal_restored, m);
}

/* =========================================================================
 * 6. TPM NV Index + Monotonic Counter Lifecycle
 * ========================================================================= */
static int nv_undefine(TBS_HCONTEXT h, uint32_t idx) {
    uint8_t c[40], r[64]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000122); p += 4; /* NV_UndefineSpace */
    wr32(p, 0x40000001); p += 4; /* TPM_RH_OWNER */
    wr32(p, idx); p += 4;
    p = wr_pw_auth(p);
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

static int nv_define(TBS_HCONTEXT h, uint32_t idx, uint32_t attrs, uint16_t dataSize) {
    uint8_t c[80], r[64]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x0000012A); p += 4; /* NV_DefineSpace */
    wr32(p, 0x40000001); p += 4; /* TPM_RH_OWNER */
    p = wr_pw_auth(p);
    wr16(p, 0); p += 2; /* auth empty */
    wr16(p, 14); p += 2; /* TPMS_NV_PUBLIC: idx(4)+hash(2)+attrs(4)+policy(2)+size(2) = 14 */
    wr32(p, idx); p += 4;
    wr16(p, 0x000B); p += 2; /* SHA256 */
    wr32(p, attrs); p += 4;
    wr16(p, 0); p += 2; /* empty authPolicy */
    wr16(p, dataSize); p += 2;
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

static int nv_write(TBS_HCONTEXT h, uint32_t idx, const uint8_t *data, uint16_t len) {
    uint8_t c[160], r[64]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000137); p += 4; /* NV_Write */
    wr32(p, idx); p += 4; wr32(p, idx); p += 4;
    p = wr_pw_auth(p);
    wr16(p, len); p += 2; memcpy(p, data, len); p += len;
    wr16(p, 0); p += 2; /* offset = 0 */
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

static int nv_read(TBS_HCONTEXT h, uint32_t idx, uint8_t *out, uint16_t len) {
    uint8_t c[64], r[256]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x0000014E); p += 4; /* NV_Read */
    wr32(p, idx); p += 4; wr32(p, idx); p += 4;
    p = wr_pw_auth(p);
    wr16(p, len); p += 2; wr16(p, 0); p += 2;
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    if (tbs_exec(h, c, cl, r, &rl, &rc) != TBS_SUCCESS || rc != 0 || rd16(r + 14) != len) return 0;
    memcpy(out, r + 16, len);
    return 1;
}

static int nv_increment(TBS_HCONTEXT h, uint32_t idx) {
    uint8_t c[40], r[64]; uint8_t *p = c;
    wr16(p, 0x8002); p += 2; wr32(p, 0); p += 4; wr32(p, 0x00000134); p += 4; /* NV_Increment */
    wr32(p, idx); p += 4; wr32(p, idx); p += 4;
    p = wr_pw_auth(p);
    uint32_t cl = (uint32_t)(p - c); wr32(c + 2, cl);
    uint32_t rl = sizeof(r), rc = 0;
    return (tbs_exec(h, c, cl, r, &rl, &rc) == TBS_SUCCESS && rc == 0);
}

static void test_nv_and_counter(TBS_HCONTEXT h) {
    const uint32_t idx = 0x01800044;
    nv_undefine(h, idx);
    /* TPMA_NV_OWNERWRITE(1<<1) | AUTHWRITE(1<<2) | OWNERREAD(1<<17) | AUTHREAD(1<<18) | COUNTER(1<<4) = 0x00060016 */
    int def = nv_define(h, idx, 0x00060016U, 8);
    int inc1 = def && nv_increment(h, idx);
    uint8_t b1[8] = {0}, b2[8] = {0};
    int r1 = inc1 && nv_read(h, idx, b1, 8);
    int inc2 = r1 && nv_increment(h, idx);
    int r2 = inc2 && nv_read(h, idx, b2, 8);
    uint64_t v1 = 0, v2 = 0;
    for (int i = 0; i < 8; i++) { v1 = (v1 << 8) | b1[i]; v2 = (v2 << 8) | b2[i]; }
    int undef = nv_undefine(h, idx);
    char m[128]; snprintf(m, sizeof(m), "def=%d v1=%llu v2=%llu monotonic=%d undef=%d", def, v1, v2, (v2 == v1 + 1), undef);
    rec("TPM2_NV Monotonic Counter Lifecycle", def && r1 && r2 && (v2 == v1 + 1) && undef, m);
}

/* =========================================================================
 * 7. On-Disk PCPKSP Plaintext Private-Key Leakage Audit
 * ========================================================================= */
static int buf_contains_window8(const uint8_t *hay, size_t hayLen, const uint8_t *needle, size_t needleLen) {
    if (hayLen < 8 || needleLen < 8) return 0;
    for (size_t off = 0; off + 8 <= needleLen; off += 4) {
        uint8_t rev[8];
        for (int i = 0; i < 8; i++) rev[i] = needle[off + 7 - i];
        for (size_t i = 0; i + 8 <= hayLen; i++) {
            if (memcmp(hay + i, needle + off, 8) == 0 || memcmp(hay + i, rev, 8) == 0) return 1;
        }
    }
    return 0;
}

static void scan_dir_for_secret(const wchar_t *dir, const uint8_t *secret, size_t secLen, int *filesScanned, int *pcpHeaderSeen, int *leaksFound) {
    wchar_t pat[MAX_PATH];
    swprintf(pat, MAX_PATH, L"%s\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        wchar_t full[MAX_PATH];
        swprintf(full, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            scan_dir_for_secret(full, secret, secLen, filesScanned, pcpHeaderSeen, leaksFound);
        } else {
            HANDLE f = CreateFileW(full, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) {
                DWORD sz = GetFileSize(f, NULL);
                if (sz > 0 && sz < 1024 * 1024) {
                    uint8_t *buf = (uint8_t *)malloc(sz);
                    DWORD rd = 0;
                    if (ReadFile(f, buf, sz, &rd, NULL) && rd == sz) {
                        (*filesScanned)++;
                        /* Windows PCP_KEY_BLOB_WIN8 magic: 'M','P','C','P' (0x4D504350) or 'P','C','P','M' */
                        for (DWORD i = 0; i + 4 <= rd; i++) {
                            if (memcmp(buf + i, "PCPM", 4) == 0 || memcmp(buf + i, "MPCP", 4) == 0 ||
                                memcmp(buf + i, "PCPK", 4) == 0 || memcmp(buf + i, "KCPM", 4) == 0) {
                                (*pcpHeaderSeen)++; break;
                            }
                        }
                        if (buf_contains_window8(buf, rd, secret, secLen)) (*leaksFound)++;
                    }
                    free(buf);
                }
                CloseHandle(f);
            }
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
}

static void test_on_disk_plaintext_audit(void) {
    NCRYPT_PROV_HANDLE hProv = 0;
    if (NCryptOpenStorageProvider(&hProv, MS_PLATFORM_CRYPTO_PROVIDER, 0) != ERROR_SUCCESS) {
        rec("On-Disk PCPKSP Plaintext Secret Audit", 0, "Cannot open MS_PLATFORM_CRYPTO_PROVIDER"); return;
    }

    /* Generate SW RSA-2048 & ECC-P256 keys, import into TPM, scan ALL PCPKSP files on NVMe */
    BCRYPT_ALG_HANDLE haR = NULL, haE = NULL;
    BCRYPT_KEY_HANDLE hkR = NULL, hkE = NULL;
    BCryptOpenAlgorithmProvider(&haR, BCRYPT_RSA_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
    BCryptGenerateKeyPair(haR, &hkR, 2048, 0); BCryptFinalizeKeyPair(hkR, 0);
    ULONG rLen = 0; BCryptExportKey(hkR, NULL, BCRYPT_RSAFULLPRIVATE_BLOB, NULL, 0, &rLen, 0);
    uint8_t *rBlob = (uint8_t *)malloc(rLen);
    BCryptExportKey(hkR, NULL, BCRYPT_RSAFULLPRIVATE_BLOB, rBlob, rLen, &rLen, 0);
    BCRYPT_RSAKEY_BLOB *rh = (BCRYPT_RSAKEY_BLOB *)rBlob;
    const uint8_t *rsaPrivBytes = rBlob + sizeof(BCRYPT_RSAKEY_BLOB) + rh->cbPublicExp + rh->cbModulus;
    size_t rsaPrivLen = rLen - (size_t)(rsaPrivBytes - rBlob); /* p, q, dP, dQ, qInv, d */

    BCryptOpenAlgorithmProvider(&haE, BCRYPT_ECDSA_P256_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
    BCryptGenerateKeyPair(haE, &hkE, 256, 0); BCryptFinalizeKeyPair(hkE, 0);
    ULONG eLen = 0; BCryptExportKey(hkE, NULL, BCRYPT_ECCPRIVATE_BLOB, NULL, 0, &eLen, 0);
    uint8_t *eBlob = (uint8_t *)malloc(eLen);
    BCryptExportKey(hkE, NULL, BCRYPT_ECCPRIVATE_BLOB, eBlob, eLen, &eLen, 0);
    BCRYPT_ECCKEY_BLOB *eh = (BCRYPT_ECCKEY_BLOB *)eBlob;
    const uint8_t *eccPrivBytes = eBlob + sizeof(BCRYPT_ECCKEY_BLOB) + eh->cbKey * 2;
    size_t eccPrivLen = eh->cbKey; /* 32-byte private scalar d */

    wchar_t knR[] = L"RasPutWin_PlaintextAudit_RSA";
    wchar_t knE[] = L"RasPutWin_PlaintextAudit_ECC";
    BCryptBuffer nbR = { sizeof(knR), NCRYPTBUFFER_PKCS_KEY_NAME, knR };
    BCryptBufferDesc bdR = { BCRYPTBUFFER_VERSION, 1, &nbR };
    BCryptBuffer nbE = { sizeof(knE), NCRYPTBUFFER_PKCS_KEY_NAME, knE };
    BCryptBufferDesc bdE = { BCRYPTBUFFER_VERSION, 1, &nbE };
    NCRYPT_KEY_HANDLE hTpmR = 0, hTpmE = 0;
    SECURITY_STATUS sr = NCryptImportKey(hProv, 0, BCRYPT_RSAFULLPRIVATE_BLOB, &bdR, &hTpmR, rBlob, rLen, NCRYPT_MACHINE_KEY_FLAG | NCRYPT_OVERWRITE_KEY_FLAG);
    SECURITY_STATUS se = NCryptImportKey(hProv, 0, BCRYPT_ECCPRIVATE_BLOB, &bdE, &hTpmE, eBlob, eLen, NCRYPT_MACHINE_KEY_FLAG | NCRYPT_OVERWRITE_KEY_FLAG);

    int filesR = 0, pcpR = 0, leaksR = 0;
    int filesE = 0, pcpE = 0, leaksE = 0;
    const wchar_t *dirs[] = {
        L"C:\\ProgramData\\Microsoft\\Crypto\\PCPKSP",
        L"C:\\Windows\\ServiceProfiles\\LocalService\\AppData\\Roaming\\Microsoft\\Crypto\\PCPKSP",
        L"C:\\ProgramData\\Microsoft\\Crypto\\Keys"
    };
    for (int i = 0; i < 3; i++) {
        scan_dir_for_secret(dirs[i], rsaPrivBytes, rsaPrivLen, &filesR, &pcpR, &leaksR);
        scan_dir_for_secret(dirs[i], eccPrivBytes, eccPrivLen, &filesE, &pcpE, &leaksE);
    }

    if (hTpmR) NCryptDeleteKey(hTpmR, 0);
    if (hTpmE) NCryptDeleteKey(hTpmE, 0);
    free(rBlob); free(eBlob);
    BCryptDestroyKey(hkR); BCryptCloseAlgorithmProvider(haR, 0);
    BCryptDestroyKey(hkE); BCryptCloseAlgorithmProvider(haE, 0);
    NCryptFreeObject(hProv);

    char m[200];
    snprintf(m, sizeof(m), "impR=0x%lX impE=0x%lX filesScanned=%d tpmWrappedBlobs=%d plaintextLeaks=%d",
             (unsigned long)sr, (unsigned long)se, filesR, pcpR, leaksR + leaksE);
    rec("On-Disk PCPKSP Plaintext Secret Audit", (sr == 0 && se == 0 && filesR > 0 && (leaksR + leaksE) == 0), m);
}

/* =========================================================================
 * 8. Cold Power-Down Persistence (Create / Verify / Clean)
 * ========================================================================= */
#define PERSIST_NV_IDX  0x01800055U
#define PERSIST_FILE    "C:\\RasPutWin\\tools\\persist_state.bin"

typedef struct _PERSIST_REC {
    DWORD    magic;
    uint8_t  nvSentinel[32];
    DWORD    rsa2048PubLen; uint8_t rsa2048Pub[600];
    DWORD    rsa2048SigLen; uint8_t rsa2048Sig[512];
    DWORD    rsa4096Present;
    DWORD    rsa4096PubLen; uint8_t rsa4096Pub[600];
    DWORD    rsa4096SigLen; uint8_t rsa4096Sig[512];
    DWORD    ecc256PubLen;  uint8_t ecc256Pub[128];
    DWORD    ecc256SigLen;  uint8_t ecc256Sig[128];
    DWORD    ecc521Present;
    DWORD    ecc521PubLen;  uint8_t ecc521Pub[200];
    DWORD    ecc521SigLen;  uint8_t ecc521Sig[200];
} PERSIST_REC;

static int persist_create(void) {
    PERSIST_REC recData; ZeroMemory(&recData, sizeof(recData));
    recData.magic = 0x52505750U;
    memcpy(recData.nvSentinel, "RasPutWin-ColdPowerCut-20261218!", 32);

    /* 1. Write NV index 0x01800055 */
    TBS_CONTEXT_PARAMS2 tp = { TBS_CONTEXT_VERSION_TWO, { 0 } }; tp.includeTpm20 = 1;
    TBS_HCONTEXT hTbs = NULL;
    if (Tbsi_Context_Create((PCTBS_CONTEXT_PARAMS)&tp, &hTbs) != TBS_SUCCESS) return 1;
    nv_undefine(hTbs, PERSIST_NV_IDX);
    int nvOk = nv_define(hTbs, PERSIST_NV_IDX, 0x00060006U, 32) && nv_write(hTbs, PERSIST_NV_IDX, recData.nvSentinel, 32);
    Tbsip_Context_Close(hTbs);
    rec("Persist-Create NV Index 0x01800055", nvOk, nvOk ? "32-byte sentinel committed to SPI NOR" : "NV write failed");

    /* 2. Create persisted CNG keys in MS_PLATFORM_CRYPTO_PROVIDER */
    NCRYPT_PROV_HANDLE hProv = 0;
    if (NCryptOpenStorageProvider(&hProv, MS_PLATFORM_CRYPTO_PROVIDER, 0) != ERROR_SUCCESS) return 1;
    uint8_t dig256[32], dig512[64];
    sha256_buf((const uint8_t *)"PrePowerOff-Challenge-2026", 26, dig256);
    { BCRYPT_ALG_HANDLE ha=NULL; BCryptOpenAlgorithmProvider(&ha, BCRYPT_SHA512_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
      BCryptHash(ha, NULL, 0, (PUCHAR)"PrePowerOff-Challenge-2026", 26, dig512, 64); BCryptCloseAlgorithmProvider(ha, 0); }

    BCRYPT_PKCS1_PADDING_INFO pkcs = { BCRYPT_SHA256_ALGORITHM };

    /* RSA-2048 */
    NCRYPT_KEY_HANDLE hk = 0; DWORD bits = 2048, usage = NCRYPT_ALLOW_ALL_USAGES;
    SECURITY_STATUS st = NCryptCreatePersistedKey(hProv, &hk, BCRYPT_RSA_ALGORITHM, L"RasPutWin_ColdPersist_RSA2048", 0, NCRYPT_MACHINE_KEY_FLAG | NCRYPT_OVERWRITE_KEY_FLAG);
    if (st == 0) st = NCryptSetProperty(hk, NCRYPT_LENGTH_PROPERTY, (PBYTE)&bits, sizeof(bits), 0);
    if (st == 0) NCryptSetProperty(hk, NCRYPT_KEY_USAGE_PROPERTY, (PBYTE)&usage, sizeof(usage), 0);
    if (st == 0) st = NCryptFinalizeKey(hk, 0);
    if (st == 0) st = NCryptExportKey(hk, 0, BCRYPT_RSAPUBLIC_BLOB, NULL, recData.rsa2048Pub, sizeof(recData.rsa2048Pub), &recData.rsa2048PubLen, 0);
    if (st == 0) st = NCryptSignHash(hk, &pkcs, dig256, 32, recData.rsa2048Sig, sizeof(recData.rsa2048Sig), &recData.rsa2048SigLen, BCRYPT_PAD_PKCS1);
    if (hk) NCryptFreeObject(hk);
    rec("Persist-Create RSA-2048 Key", st == 0, st == 0 ? "Created & signed pre-poweroff challenge" : "Failed");

    /* RSA-4096 (if CNG supports) */
    hk = 0; bits = 4096;
    st = NCryptCreatePersistedKey(hProv, &hk, BCRYPT_RSA_ALGORITHM, L"RasPutWin_ColdPersist_RSA4096", 0, NCRYPT_MACHINE_KEY_FLAG | NCRYPT_OVERWRITE_KEY_FLAG);
    if (st == 0) st = NCryptSetProperty(hk, NCRYPT_LENGTH_PROPERTY, (PBYTE)&bits, sizeof(bits), 0);
    if (st == 0) NCryptSetProperty(hk, NCRYPT_KEY_USAGE_PROPERTY, (PBYTE)&usage, sizeof(usage), 0);
    if (st == 0) st = NCryptFinalizeKey(hk, 0);
    if (st == 0) st = NCryptExportKey(hk, 0, BCRYPT_RSAPUBLIC_BLOB, NULL, recData.rsa4096Pub, sizeof(recData.rsa4096Pub), &recData.rsa4096PubLen, 0);
    if (st == 0) st = NCryptSignHash(hk, &pkcs, dig256, 32, recData.rsa4096Sig, sizeof(recData.rsa4096Sig), &recData.rsa4096SigLen, BCRYPT_PAD_PKCS1);
    if (hk) NCryptFreeObject(hk);
    recData.rsa4096Present = (st == 0);
    printf("[INFO] %-46s present=%u (st=0x%lX)\n", "Persist-Create RSA-4096 Key", recData.rsa4096Present, (unsigned long)st);

    /* ECDSA P-256 */
    hk = 0;
    st = NCryptCreatePersistedKey(hProv, &hk, BCRYPT_ECDSA_P256_ALGORITHM, L"RasPutWin_ColdPersist_P256", 0, NCRYPT_MACHINE_KEY_FLAG | NCRYPT_OVERWRITE_KEY_FLAG);
    if (st == 0) st = NCryptFinalizeKey(hk, 0);
    if (st == 0) st = NCryptExportKey(hk, 0, BCRYPT_ECCPUBLIC_BLOB, NULL, recData.ecc256Pub, sizeof(recData.ecc256Pub), &recData.ecc256PubLen, 0);
    if (st == 0) st = NCryptSignHash(hk, NULL, dig256, 32, recData.ecc256Sig, sizeof(recData.ecc256Sig), &recData.ecc256SigLen, 0);
    if (hk) NCryptFreeObject(hk);
    rec("Persist-Create ECDSA-P256 Key", st == 0, st == 0 ? "Created & signed pre-poweroff challenge" : "Failed");

    /* ECDSA P-384 */
    hk = 0;
    st = NCryptCreatePersistedKey(hProv, &hk, BCRYPT_ECDSA_P384_ALGORITHM, L"RasPutWin_ColdPersist_P384", 0, NCRYPT_MACHINE_KEY_FLAG | NCRYPT_OVERWRITE_KEY_FLAG);
    if (st == 0) st = NCryptFinalizeKey(hk, 0);
    if (st == 0) st = NCryptExportKey(hk, 0, BCRYPT_ECCPUBLIC_BLOB, NULL, recData.ecc521Pub, sizeof(recData.ecc521Pub), &recData.ecc521PubLen, 0);
    if (st == 0) {
        uint8_t dig384[48]; BCRYPT_ALG_HANDLE h384 = NULL;
        BCryptOpenAlgorithmProvider(&h384, BCRYPT_SHA384_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
        BCryptHash(h384, NULL, 0, (PUCHAR)"PrePowerOff-Challenge-2026", 26, dig384, 48);
        BCryptCloseAlgorithmProvider(h384, 0);
        st = NCryptSignHash(hk, NULL, dig384, 48, recData.ecc521Sig, sizeof(recData.ecc521Sig), &recData.ecc521SigLen, 0);
    }
    if (hk) NCryptFreeObject(hk);
    recData.ecc521Present = (st == 0);
    rec("Persist-Create ECDSA-P384 Key", st == 0, st == 0 ? "Created & signed pre-poweroff challenge" : "Failed");

    NCryptFreeObject(hProv);
    FILE *f = fopen(PERSIST_FILE, "wb");
    if (!f) return 1;
    fwrite(&recData, 1, sizeof(recData), f);
    fclose(f);
    return g_fail ? 1 : 0;
}

static int verify_persisted_rsa(NCRYPT_PROV_HANDLE hProv, LPCWSTR name, const uint8_t *origPub, DWORD origPubLen, const uint8_t *preSig, DWORD preSigLen) {
    NCRYPT_KEY_HANDLE hk = 0;
    if (NCryptOpenKey(hProv, &hk, name, 0, NCRYPT_MACHINE_KEY_FLAG) != ERROR_SUCCESS) return 0;
    uint8_t pub[600]; DWORD pubLen = 0;
    int pubEq = (NCryptExportKey(hk, 0, BCRYPT_RSAPUBLIC_BLOB, NULL, pub, sizeof(pub), &pubLen, 0) == 0 && pubLen == origPubLen && memcmp(pub, origPub, pubLen) == 0);
    uint8_t digPre[32], digPost[32], postSig[512]; DWORD postSigLen = 0;
    sha256_buf((const uint8_t *)"PrePowerOff-Challenge-2026", 26, digPre);
    sha256_buf((const uint8_t *)"PostPowerOn-Challenge-2026", 26, digPost);
    BCRYPT_PKCS1_PADDING_INFO pkcs = { BCRYPT_SHA256_ALGORITHM };
    int signedPost = (NCryptSignHash(hk, &pkcs, digPost, 32, postSig, sizeof(postSig), &postSigLen, BCRYPT_PAD_PKCS1) == 0);
    NCryptFreeObject(hk);

    BCRYPT_ALG_HANDLE ha = NULL; BCRYPT_KEY_HANDLE hSw = NULL;
    BCryptOpenAlgorithmProvider(&ha, BCRYPT_RSA_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
    BCryptImportKeyPair(ha, NULL, BCRYPT_RSAPUBLIC_BLOB, &hSw, (PUCHAR)origPub, origPubLen, 0);
    int vPre = (BCryptVerifySignature(hSw, &pkcs, digPre, 32, (PUCHAR)preSig, preSigLen, BCRYPT_PAD_PKCS1) == 0);
    int vPost = signedPost && (BCryptVerifySignature(hSw, &pkcs, digPost, 32, postSig, postSigLen, BCRYPT_PAD_PKCS1) == 0);
    BCryptDestroyKey(hSw); BCryptCloseAlgorithmProvider(ha, 0);
    return pubEq && vPre && vPost;
}

static int verify_persisted_ecc(NCRYPT_PROV_HANDLE hProv, LPCWSTR name, LPCWSTR alg, LPCWSTR hashAlg, ULONG hashLen, const uint8_t *origPub, DWORD origPubLen, const uint8_t *preSig, DWORD preSigLen) {
    NCRYPT_KEY_HANDLE hk = 0;
    if (NCryptOpenKey(hProv, &hk, name, 0, NCRYPT_MACHINE_KEY_FLAG) != ERROR_SUCCESS) return 0;
    uint8_t pub[200]; DWORD pubLen = 0;
    int pubEq = (NCryptExportKey(hk, 0, BCRYPT_ECCPUBLIC_BLOB, NULL, pub, sizeof(pub), &pubLen, 0) == 0 && pubLen == origPubLen && memcmp(pub, origPub, pubLen) == 0);
    uint8_t digPre[64], digPost[64], postSig[200]; DWORD postSigLen = 0;
    BCRYPT_ALG_HANDLE hh = NULL; BCryptOpenAlgorithmProvider(&hh, hashAlg, MS_PRIMITIVE_PROVIDER, 0);
    BCryptHash(hh, NULL, 0, (PUCHAR)"PrePowerOff-Challenge-2026", 26, digPre, hashLen);
    BCryptHash(hh, NULL, 0, (PUCHAR)"PostPowerOn-Challenge-2026", 26, digPost, hashLen);
    BCryptCloseAlgorithmProvider(hh, 0);
    int signedPost = (NCryptSignHash(hk, NULL, digPost, hashLen, postSig, sizeof(postSig), &postSigLen, 0) == 0);
    NCryptFreeObject(hk);

    BCRYPT_ALG_HANDLE ha = NULL; BCRYPT_KEY_HANDLE hSw = NULL;
    BCryptOpenAlgorithmProvider(&ha, alg, MS_PRIMITIVE_PROVIDER, 0);
    BCryptImportKeyPair(ha, NULL, BCRYPT_ECCPUBLIC_BLOB, &hSw, (PUCHAR)origPub, origPubLen, 0);
    int vPre = (BCryptVerifySignature(hSw, NULL, digPre, hashLen, (PUCHAR)preSig, preSigLen, 0) == 0);
    int vPost = signedPost && (BCryptVerifySignature(hSw, NULL, digPost, hashLen, postSig, postSigLen, 0) == 0);
    BCryptDestroyKey(hSw); BCryptCloseAlgorithmProvider(ha, 0);
    return pubEq && vPre && vPost;
}

static int persist_verify(void) {
    PERSIST_REC recData;
    FILE *f = fopen(PERSIST_FILE, "rb");
    if (!f || fread(&recData, 1, sizeof(recData), f) != sizeof(recData) || recData.magic != 0x52505750U) {
        if (f) fclose(f);
        rec("Persist-Verify State File", 0, "Missing or corrupt persist_state.bin"); return 1;
    }
    fclose(f);

    /* 1. Verify NV index 0x01800055 survived cold AC power cut */
    TBS_CONTEXT_PARAMS2 tp = { TBS_CONTEXT_VERSION_TWO, { 0 } }; tp.includeTpm20 = 1;
    TBS_HCONTEXT hTbs = NULL;
    uint8_t gotNv[32] = {0};
    int nvOk = 0;
    if (Tbsi_Context_Create((PCTBS_CONTEXT_PARAMS)&tp, &hTbs) == TBS_SUCCESS) {
        nvOk = nv_read(hTbs, PERSIST_NV_IDX, gotNv, 32) && memcmp(gotNv, recData.nvSentinel, 32) == 0;
        Tbsip_Context_Close(hTbs);
    }
    rec("Cold-PowerOff Survive: TPM NV 0x01800055", nvOk, nvOk ? "32-byte sentinel byte-for-byte intact!" : "MISMATCH/LOST");

    NCRYPT_PROV_HANDLE hProv = 0;
    if (NCryptOpenStorageProvider(&hProv, MS_PLATFORM_CRYPTO_PROVIDER, 0) != ERROR_SUCCESS) return 1;

    int okR2 = verify_persisted_rsa(hProv, L"RasPutWin_ColdPersist_RSA2048", recData.rsa2048Pub, recData.rsa2048PubLen, recData.rsa2048Sig, recData.rsa2048SigLen);
    rec("Cold-PowerOff Survive: RSA-2048 Key", okR2, okR2 ? "PubKey exact + Pre/Post signatures verified!" : "FAILED");

    if (recData.rsa4096Present) {
        int okR4 = verify_persisted_rsa(hProv, L"RasPutWin_ColdPersist_RSA4096", recData.rsa4096Pub, recData.rsa4096PubLen, recData.rsa4096Sig, recData.rsa4096SigLen);
        rec("Cold-PowerOff Survive: RSA-4096 Key", okR4, okR4 ? "PubKey exact + Pre/Post signatures verified!" : "FAILED");
    }

    int okE2 = verify_persisted_ecc(hProv, L"RasPutWin_ColdPersist_P256", BCRYPT_ECDSA_P256_ALGORITHM, BCRYPT_SHA256_ALGORITHM, 32, recData.ecc256Pub, recData.ecc256PubLen, recData.ecc256Sig, recData.ecc256SigLen);
    rec("Cold-PowerOff Survive: ECDSA-P256 Key", okE2, okE2 ? "PubKey exact + Pre/Post signatures verified!" : "FAILED");

    if (recData.ecc521Present) {
        int okE3 = verify_persisted_ecc(hProv, L"RasPutWin_ColdPersist_P384", BCRYPT_ECDSA_P384_ALGORITHM, BCRYPT_SHA384_ALGORITHM, 48, recData.ecc521Pub, recData.ecc521PubLen, recData.ecc521Sig, recData.ecc521SigLen);
        rec("Cold-PowerOff Survive: ECDSA-P384 Key", okE3, okE3 ? "PubKey exact + Pre/Post signatures verified!" : "FAILED");
    }

    NCryptFreeObject(hProv);
    return g_fail ? 1 : 0;
}

static void persist_clean(void) {
    TBS_CONTEXT_PARAMS2 tp = { TBS_CONTEXT_VERSION_TWO, { 0 } }; tp.includeTpm20 = 1;
    TBS_HCONTEXT hTbs = NULL;
    if (Tbsi_Context_Create((PCTBS_CONTEXT_PARAMS)&tp, &hTbs) == TBS_SUCCESS) {
        nv_undefine(hTbs, PERSIST_NV_IDX);
        Tbsip_Context_Close(hTbs);
    }
    NCRYPT_PROV_HANDLE hProv = 0;
    if (NCryptOpenStorageProvider(&hProv, MS_PLATFORM_CRYPTO_PROVIDER, 0) == ERROR_SUCCESS) {
        const wchar_t *names[] = { L"RasPutWin_ColdPersist_RSA2048", L"RasPutWin_ColdPersist_RSA4096", L"RasPutWin_ColdPersist_P256", L"RasPutWin_ColdPersist_P384" };
        for (int i = 0; i < 4; i++) {
            NCRYPT_KEY_HANDLE hk = 0;
            if (NCryptOpenKey(hProv, &hk, names[i], 0, NCRYPT_MACHINE_KEY_FLAG) == ERROR_SUCCESS) NCryptDeleteKey(hk, 0);
        }
        NCryptFreeObject(hProv);
    }
    DeleteFileA(PERSIST_FILE);
    printf("Cleaned persistence test state.\n");
}

int main(int argc, char **argv) {
    const char *mode = (argc >= 2) ? argv[1] : "ops";
    if (strcmp(mode, "persist-create") == 0) return persist_create();
    if (strcmp(mode, "persist-verify") == 0) return persist_verify();
    if (strcmp(mode, "persist-clean") == 0)  { persist_clean(); return 0; }

    printf("===============================================================================\n");
    printf(" RasPutWin Comprehensive Windows TPM 2.0 Operations & Security Audit\n");
    printf("===============================================================================\n");

    TBS_CONTEXT_PARAMS2 tp = { TBS_CONTEXT_VERSION_TWO, { 0 } }; tp.includeTpm20 = 1;
    TBS_HCONTEXT hTbs = NULL;
    if (Tbsi_Context_Create((PCTBS_CONTEXT_PARAMS)&tp, &hTbs) != TBS_SUCCESS) {
        rec("TBS_Context_Create", 0, "Failed to open TBS"); return 1;
    }

    int r1024 = test_parms_rsa(hTbs, 1024), r2048 = test_parms_rsa(hTbs, 2048);
    int r3072 = test_parms_rsa(hTbs, 3072), r4096 = test_parms_rsa(hTbs, 4096);
    char m[200];
    snprintf(m, sizeof(m), "RSA-1024=%d RSA-2048=%d RSA-3072=%d RSA-4096=%d", r1024, r2048, r3072, r4096);
    rec("TPM2_TestParms (All RSA Sizes 1024..4096)", r1024 && r2048 && r3072 && r4096, m);

    int e192 = test_parms_ecc(hTbs, 1), e224 = test_parms_ecc(hTbs, 2), e256 = test_parms_ecc(hTbs, 3);
    int e384 = test_parms_ecc(hTbs, 4), e521 = test_parms_ecc(hTbs, 5), bn256 = test_parms_ecc(hTbs, 0x10), bn638 = test_parms_ecc(hTbs, 0x11);
    snprintf(m, sizeof(m), "P192=%d P224=%d P256=%d P384=%d P521=%d BN256=%d BN638=%d", e192, e224, e256, e384, e521, bn256, bn638);
    rec("TPM2_TestParms (All ECC Curves)", e192 && e224 && e256 && e384 && e521 && bn256 && bn638, m);

    int a128 = test_parms_aes(hTbs, 128), a192 = test_parms_aes(hTbs, 192), a256 = test_parms_aes(hTbs, 256);
    snprintf(m, sizeof(m), "AES-128=%d AES-192=%d AES-256=%d", a128, a192, a256);
    rec("TPM2_TestParms (All AES Key Sizes)", a128 && a192 && a256, m);

    test_raw_rsa_full_lifecycle(hTbs, 3072);
    test_raw_rsa_full_lifecycle(hTbs, 4096);
    test_raw_ecc_p521_lifecycle(hTbs);
    test_pcrs(hTbs);
    test_quote_and_certify(hTbs);
    test_pcr_seal_unseal(hTbs);
    test_nv_and_counter(hTbs);
    Tbsip_Context_Close(hTbs);

    test_on_disk_plaintext_audit();

    printf("===============================================================================\n");
    printf(" SUMMARY: PASS=%d  FAIL=%d\n", g_pass, g_fail);
    printf("===============================================================================\n");
    return g_fail ? 1 : 0;
}
