// FP helpers for one precision; included twice by simd.h (F = s/float, d/double). No include guard.
// Scalar entry points take/return T, vector ones VT (all lanes; callers zero the unused half for Q=0).

#define FN(x) SIMD_CAT(x, F)
#define SGN ((U)1 << (NB - 1))
#define EXPM ((((U)1 << EB) - 1) << MB)
#define QB ((U)1 << (MB - 1))
#define DNAN (EXPM | QB)
#define MINN ((U)1 << MB) // smallest normal
#define VK(v) ((VT){} + (T)(v))
#define K(v) ((T)(v))

SI U FN(fb)(T x) { U u; memcpy(&u, &x, sizeof u); return u; }
SI T FN(fv)(U u) { T x; memcpy(&x, &u, sizeof x); return x; }
SI int FN(isnan)(U u) { return (u & ~SGN) > EXPM; }
SI int FN(issnan)(U u) { return FN(isnan)(u) && !(u & QB); }
SI int FN(isqnan)(U u) { return FN(isnan)(u) && (u & QB); }
SI int FN(isinf)(U u) { return (u & ~SGN) == EXPM; }
SI int FN(iszero)(U u) { return !(u & ~SGN); }
SI int FN(isden)(U u) { return !(u & EXPM) && (u & ~SGN); }
// [UIT 0085] The bits go through an empty asm: clang otherwise turns the "is it a denormal" bit test into a float
// compare with zero, which the host's DAZ (set under FZ) answers "zero", so nothing was flushed: FMAX/FMIN under FZ
// returned a denormal operand's bits instead of +-0 (found by tools/tests/test_fpcr_host.c).
SI T FN(flush)(T x) { U u = FN(fb)(x); __asm__("" : "+r"(u)); return FN(isden)(u) ? FN(fv)(u & SGN) : FN(fv)(u); }
SI T FN(fz)(Cpu *c, T x) { return __builtin_expect(c->fpcr & FPCR_FZ, 0) ? FN(flush)(x) : x; }
// [UIT 0085] SIMD_FPCR_HOST (TOTK_LIFT_FPCR_HOST=1): the host MXCSR follows FPCR (rt_fpcr_write: DAZ/FTZ from FZ,
// rounding from RMode), so a compare / round / convert needs no input flushing of its own: DAZ reads a denormal input
// as zero, as FZ does. (FMIN/FMAX and the NaN fixes return operand bits and keep flushing.)
#ifdef SIMD_FPCR_HOST
SI T FN(fzd)(Cpu *c, T x) { (void)c; return x; }
#else
SI T FN(fzd)(Cpu *c, T x) { return FN(fz)(c, x); }
#endif
SI T FN(neg)(T x) { return FN(fv)(FN(fb)(x) ^ SGN); }

// FPProcessNaN(s): first signalling NaN (quietened), else first quiet NaN, else (invalid op) default NaN
SI T FN(nan1_b)(Cpu *c, T a) {
    U x = FN(fb)(a);
    if (!(c->fpcr & FPCR_DN) && FN(isnan)(x)) return FN(fv)(x | QB);
    return FN(fv)(DNAN);
}
SN T FN(nan1_v)(uint64_t fpcr, T a) { SIMD_COLD_CPU(fpcr); return FN(nan1_b)(&cc, a); }
SI T FN(nan1)(Cpu *c, T a) { return FN(nan1_v)(c->fpcr, a); }
SI T FN(nan2_b)(Cpu *c, T a, T b) {
    U x = FN(fb)(a), y = FN(fb)(b);
    if (!(c->fpcr & FPCR_DN)) {
        if (FN(issnan)(x)) return FN(fv)(x | QB);
        if (FN(issnan)(y)) return FN(fv)(y | QB);
        if (FN(isnan)(x)) return a;
        if (FN(isnan)(y)) return b;
    }
    return FN(fv)(DNAN);
}
SN T FN(nan2_v)(uint64_t fpcr, T a, T b) { SIMD_COLD_CPU(fpcr); return FN(nan2_b)(&cc, a, b); }
SI T FN(nan2)(Cpu *c, T a, T b) { return FN(nan2_v)(c->fpcr, a, b); }
SI T FN(nan3_b)(Cpu *c, T a, T b, T d) {
    U x = FN(fb)(a), y = FN(fb)(b), z = FN(fb)(d);
    if (!(c->fpcr & FPCR_DN)) {
        if (FN(issnan)(x)) return FN(fv)(x | QB);
        if (FN(issnan)(y)) return FN(fv)(y | QB);
        if (FN(issnan)(z)) return FN(fv)(z | QB);
        if (FN(isnan)(x)) return a;
        if (FN(isnan)(y)) return b;
        if (FN(isnan)(z)) return d;
    }
    return FN(fv)(DNAN);
}
SN T FN(nan3_v)(uint64_t fpcr, T a, T b, T d) { SIMD_COLD_CPU(fpcr); return FN(nan3_b)(&cc, a, b, d); }
SI T FN(nan3)(Cpu *c, T a, T b, T d) { return FN(nan3_v)(c->fpcr, a, b, d); }

// The arithmetic itself, for scalars (KK = K) and vectors (KK = VK). MADD: a + b*d (a = addend).
// RECPS/RSQRTS get their first operand already negated (FPNeg happens before NaN processing).
#define FCALC(op, a, b, d, KK)                                                                       \
    ((op) == FOP_ADD ? (a) + (b) : (op) == FOP_SUB ? (a) - (b)                                     \
   : (op) == FOP_MUL || (op) == FOP_MULX ? (a) * (b) : (op) == FOP_NMUL ? -SIMD_OPQ((a) * (b))      \
   : (op) == FOP_DIV ? (a) / (b) : (op) == FOP_ABD ? __builtin_elementwise_abs((a) - (b))          \
   : (op) == FOP_SQRT ? __builtin_elementwise_sqrt(a)                                              \
   : (op) == FOP_MADD ? __builtin_elementwise_fma(b, d, a)                                         \
   : (op) == FOP_RECPS ? __builtin_elementwise_fma(a, b, KK(2))                                    \
   : (op) == FOP_RSQRTS ? __builtin_elementwise_fma(a, b, KK(3)) * KK(0.5) : (a))

// Lanes whose fast result needs fixing: NaN results (NaN operand or invalid op), RSQRTS overflow.
#ifdef SIMD_FPCR_HOST
// [UIT 0085] a directed mode rounds an overflowing 3 + a*b to the largest finite value, not inf: flag from half of it
#define FBAD(op, r) ((op) == FOP_RSQRTS ? ((r) != (r)) | (__builtin_elementwise_abs(r) >= FN(fv)(EXPM - 1 - ((U)1 << MB))) \
                                        : (r) != (r))
#else
#define FBAD(op, r) ((op) == FOP_RSQRTS ? ((r) != (r)) | (__builtin_elementwise_abs(r) == K(INFINITY)) : (r) != (r))
#endif

// (3 + a*b) / 2 with one rounding (a already negated): halve a normal operand first, so a product beyond
// the format's range (which the fast path rounds to inf, or to the largest normal when rounding down) is exact.
SN T FN(rsqrts)(T a, T b) {
    if (__builtin_elementwise_abs(a) >= FN(fv)(2 * MINN)) return __builtin_elementwise_fma(a * K(0.5), b, K(1.5));
    if (__builtin_elementwise_abs(b) >= FN(fv)(2 * MINN)) return __builtin_elementwise_fma(a, b * K(0.5), K(1.5));
    return __builtin_elementwise_fma(a, b, K(3)) * K(0.5);
}

// ARM result for a lane flagged by FBAD (operands already flushed).
SI T FN(fix_b)(Cpu *c, int op, T a, T b, T d) {
    U x = FN(fb)(a), y = FN(fb)(b), z = FN(fb)(d);
    int nan = FN(isnan)(x) || FN(isnan)(y);
    switch (op) {
    case FOP_SQRT: return FN(nan1)(c, a); // NaN in, or negative -> default NaN
    case FOP_MADD:
        if (FN(isnan)(x) || FN(isnan)(y) || FN(isnan)(z)) {
            if (FN(isqnan)(x) && ((FN(isinf)(y) && FN(iszero)(z)) || (FN(iszero)(y) && FN(isinf)(z))))
                return FN(fv)(DNAN);
            return FN(nan3)(c, a, b, d);
        }
        return FN(fv)(DNAN);
    case FOP_MULX:
        if (!nan) return FN(fv)(((x ^ y) & SGN) | FN(fb)(K(2)));
        break;
    case FOP_RECPS:
        if (!nan) return K(2);
        break;
    case FOP_RSQRTS:
        if (!nan) {
            if ((FN(isinf)(x) && FN(iszero)(y)) || (FN(iszero)(x) && FN(isinf)(y))) return K(1.5);
            return FN(rsqrts)(a, b);
        }
        break;
    case FOP_NMUL: return FN(neg)(FN(nan2)(c, a, b));
    case FOP_ABD: return FN(fv)(FN(fb)(FN(nan2)(c, a, b)) & ~SGN);
    }
    return FN(nan2)(c, a, b);
}
SN T FN(fix_v)(uint64_t fpcr, int op, T a, T b, T d) { SIMD_COLD_CPU(fpcr); return FN(fix_b)(&cc, op, a, b, d); }
SI T FN(fix)(Cpu *c, int op, T a, T b, T d) { return FN(fix_v)(c->fpcr, op, a, b, d); }

// FMAX/FMIN/FMAXNM/FMINNM (operands already flushed)
SI T FN(minmax)(Cpu *c, int op, T a, T b) {
    U x = FN(fb)(a), y = FN(fb)(b);
    if (__builtin_expect(FN(isnan)(x) || FN(isnan)(y), 0)) {
        if (op == FOP_MAXNM || op == FOP_MINNM) {
            if (FN(isqnan)(x) && !FN(isnan)(y)) return b;
            if (FN(isqnan)(y) && !FN(isnan)(x)) return a;
        }
        return FN(nan2)(c, a, b);
    }
    if (op == FOP_MAX || op == FOP_MAXNM) return a == b ? FN(fv)(x & y) : a > b ? a : b;
    return a == b ? FN(fv)(x | y) : a < b ? a : b;
}
#define FMINMAX(op) ((op) >= FOP_MAX && (op) <= FOP_MINNM)

// FPCR.FZ / RMode path: flush inputs, round in the FPCR mode, flush tiny results (tininess is detected
// before rounding on ARM: a result rounded up to the smallest normal is recomputed toward zero).
SI T FN(slow_b)(Cpu *c, int op, T a, T b, T d) {
#pragma STDC FENV_ACCESS ON
    uint64_t fpcr = c->fpcr;
    if (fpcr & FPCR_FZ) a = FN(flush)(a), b = FN(flush)(b), d = FN(flush)(d);
    if (FMINMAX(op)) return FN(minmax)(c, op, a, b);
    // [TOTK] The game runs with FPCR.FZ set, so every FP op takes this path. The host thread is always in
    // round-to-nearest (only this code changes the mode, and it puts nearest back): with RMode nearest no switch is
    // needed. fegetround / fesetround cost ~70% of the game's CPU time otherwise (mingw sets both x87 and SSE state).
    int mode = simd_fe_mode(fpcr), changed = mode != FE_TONEAREST;
    if (changed) fesetround(mode);
    volatile T va = a, vb = b, vd = d;
    volatile T vr = op == FOP_RSQRTS ? FN(rsqrts)(va, vb) : FCALC(op, va, vb, vd, K);
    T r = vr;
    if (FBAD(op, r)) vr = FN(fix)(c, op, a, b, d), r = vr;
    if ((fpcr & FPCR_FZ) && (FN(fb)(r) & ~SGN) <= MINN && !FN(iszero)(FN(fb)(r))) {
        if ((FN(fb)(r) & ~SGN) == MINN) {
            fesetround(FE_TOWARDZERO);
            changed = 1;
            volatile T vz = FCALC(op, va, vb, vd, K);
            if ((FN(fb)(vz) & ~SGN) < MINN) r = FN(fv)(FN(fb)(r) & SGN);
        } else {
            r = FN(fv)(FN(fb)(r) & SGN);
        }
    }
    if (changed) fesetround(FE_TONEAREST);
    return r;
}
SN T FN(slow_v)(uint64_t fpcr, int op, T a, T b, T d) { SIMD_COLD_CPU(fpcr); return FN(slow_b)(&cc, op, a, b, d); }
SI T FN(slow)(Cpu *c, int op, T a, T b, T d) { return FN(slow_v)(c->fpcr, op, a, b, d); }

// Scalar FP op (constant op folds the selection). FZ alone is the host's own mode (rt_fpcr_write: MXCSR DAZ / FTZ):
// only another rounding mode takes the slow path.
SI T FN(op)(Cpu *c, int op, T a, T b, T d) {
    if (__builtin_expect(SIMD_RMODE(c), 0)) return FN(slow)(c, op, a, b, d);
    if (FMINMAX(op)) return FN(minmax)(c, op, FN(fz)(c, a), FN(fz)(c, b));
    T r = FCALC(op, a, b, d, K);
    if (__builtin_expect(FBAD(op, r), 0)) r = FN(fix)(c, op, FN(fz)(c, a), FN(fz)(c, b), FN(fz)(c, d));
    return r;
}

SI VTU FN(vsel)(VTS m, VTU x, VTU y) { return (x & (VTU)m) | (y & ~(VTU)m); }

// [UIT 0405] NaN lanes fixed across the vector (g_simd_nanvec, TOTK_FP_NANVEC=0: off). The game runs vectors with a NaN
// lane all the time (UltraTears 13d44f0 measured vslow ~530,000 calls a second in a PGO training run), and each such
// vector went lane by lane through the scalar path. For ADD, SUB, MUL, NMUL, DIV, ABD and SQRT a NaN result's ARM
// value depends on the operands alone, as fix/nan1/nan2 give it: FPCR.DN the default NaN; else a's signalling NaN
// quietened, b's signalling NaN quietened, a's quiet NaN, b's quiet NaN, else (an invalid operation: inf-inf, 0*inf,
// 0/0, inf/inf, sqrt of a negative) the default NaN; NMUL negates it, ABD clears its sign. Lanes without a NaN keep
// the vector's own result, which the scalar path computes the same way (the host's FZ is FPCR.FZ: rt_fpcr_write). A
// flushed denormal operand is not a NaN, so flushing does not matter. The other ops (MADD, MULX, RECPS, RSQRTS, the
// min/max family) and another rounding mode take the scalar path as before. Only this out-of-line function changes:
// the inlined fast path vop, and so the game functions' shape and their PGO profile, stay as they were.
// tools/tests/test_nanvec.c checks both paths bit for bit.
SI int FN(nanvec_op)(int op) {
    return op == FOP_ADD || op == FOP_SUB || op == FOP_MUL || op == FOP_NMUL || op == FOP_DIV || op == FOP_ABD || op == FOP_SQRT;
}
SI VT FN(vnanfix)(Cpu *c, int op, VT a, VT b, VT r) {
    const VTU sgn = (VTU){} + SGN, expm = (VTU){} + EXPM, qb = (VTU){} + QB, dnan = (VTU){} + DNAN;
    VTU x = (VTU)a, y = (VTU)b, fixd;
    if (op == FOP_SQRT) y = (VTU){};   // one operand: b is not read
    if (c->fpcr & FPCR_DN) fixd = dnan;
    else {
        VTS na = (x & ~sgn) > expm, nb = (y & ~sgn) > expm;
        VTS sa = na & ((x & qb) == 0), sb = nb & ((y & qb) == 0);
        fixd = FN(vsel)(sa | (na & ~sb), x | qb, FN(vsel)(nb, y | qb, dnan));
    }
    if (op == FOP_NMUL) fixd ^= sgn;
    if (op == FOP_ABD) fixd &= ~sgn;
    return (VT)FN(vsel)(r != r, fixd, (VTU)r);
}

SI VT FN(vslow_b)(Cpu *c, int op, VT a, VT b, VT d) {
    if (g_simd_nanvec && !(c->fpcr & FPCR_RM) && FN(nanvec_op)(op))
        return FN(vnanfix)(c, op, a, b, FCALC(op, a, b, d, VK));
    VT r;
    for (int i = 0; i < NL; i++) r[i] = FN(op)(c, op, a[i], b[i], d[i]);
    return r;
}
SN VT FN(vslow_v)(uint64_t fpcr, int op, VT a, VT b, VT d) { SIMD_COLD_CPU(fpcr); return FN(vslow_b)(&cc, op, a, b, d); }
SI VT FN(vslow)(Cpu *c, int op, VT a, VT b, VT d) { return FN(vslow_v)(c->fpcr, op, a, b, d); }

// Vector FP op: native lanes, any NaN (or FPCR.FZ/RMode) reruns all lanes through the scalar path.
SI VT FN(vfz)(Cpu *c, VT a);
SI VT FN(vop)(Cpu *c, int op, VT a, VT b, VT d) {
    if (__builtin_expect(SIMD_RMODE(c), 0)) return FN(vslow)(c, op, a, b, d);
    VT r;
    if (FMINMAX(op)) {
        a = FN(vfz)(c, a), b = FN(vfz)(c, b);   // the result is an operand's bits: flushed as ARM's FZ would
        if (__builtin_expect(__builtin_reduce_or((a != a) | (b != b)) != 0, 0)) return FN(vslow)(c, op, a, b, d);
        VTU x = (VTU)a, y = (VTU)b;
        if (op == FOP_MAX || op == FOP_MAXNM)
            r = (VT)FN(vsel)(a > b, x, FN(vsel)(a == b, x & y, y));
        else
            r = (VT)FN(vsel)(a < b, x, FN(vsel)(a == b, x | y, y));
        return r;
    }
    r = FCALC(op, a, b, d, VK);
    if (__builtin_expect(__builtin_reduce_or(FBAD(op, r)) != 0, 0)) return FN(vslow)(c, op, a, b, d);
    return r;
}

SI VT FN(vfz)(Cpu *c, VT a) {
    if (__builtin_expect(c->fpcr & FPCR_FZ, 0)) {
        VTU u = SIMD_OPAQUE((VTU)a), mag = u & ~((VTU){} + SGN);   // opaque: see FN(flush)
        VTS den = (mag != 0) & ((u & EXPM) == 0);
        a = (VT)FN(vsel)(den, u & SGN, u);
    }
    return a;
}
#ifdef SIMD_FPCR_HOST
SI VT FN(vfzd)(Cpu *c, VT a) { (void)c; return a; }
#else
SI VT FN(vfzd)(Cpu *c, VT a) { return FN(vfz)(c, a); }
#endif

// ---- compares
SI uint64_t FN(cmp)(Cpu *c, T a, T b) { // FCMP NZCV
    a = FN(fzd)(c, a), b = FN(fzd)(c, b);
    return a == b ? 0x60000000ull : a < b ? 0x80000000ull : a > b ? 0x20000000ull : 0x30000000ull;
}
// FCMEQ/FCMGE/FCMGT/FACGE/FACGT (op 0..4)
SI VTU FN(vcmp)(Cpu *c, int op, VT a, VT b) {
    a = FN(vfzd)(c, a), b = FN(vfzd)(c, b);
    if (op >= 3) a = __builtin_elementwise_abs(a), b = __builtin_elementwise_abs(b);
    switch (op) {
    case 0: return (VTU)(a == b);
    case 1: case 3: return (VTU)(a >= b);
    default: return (VTU)(a > b);
    }
}

// ---- rounding to integral (FRINT*): rm 0 N, 1 P, 2 M, 3 Z, 4 A; 5 X / 6 I = FPCR mode
// (rint = ties-to-even: the host stays in round-to-nearest outside the slow paths; no roundeven in MinGW's CRT)
#ifdef SIMD_FPCR_HOST
// [UIT 0085] ties away from zero with exact steps only: the compiler's round() adds a near-half in the current
// rounding mode, which is wrong once MXCSR follows FPCR. x - trunc(x) and trunc(x) +- 1 are exact (|x| < 2^MB).
SI T FN(rnda)(T x) {
    T t = __builtin_elementwise_trunc(x);
    return __builtin_elementwise_abs(x - t) >= K(0.5) ? t + __builtin_copysign(K(1), x) : t;
}
SI VT FN(vrnda)(VT x) {
    VT t = __builtin_elementwise_trunc(x), one = (VT)(((VTU)x & SGN) | (VTU)VK(1));
    return (VT)FN(vsel)(__builtin_elementwise_abs(x - t) >= VK(0.5), (VTU)(t + one), (VTU)t);
}
#define SIMD_RNDA(x) FN(rnda)(x)
#define SIMD_VRNDA(x) FN(vrnda)(x)
#else
#define SIMD_RNDA(x) __builtin_elementwise_round(x)
#define SIMD_VRNDA(x) __builtin_elementwise_round(x)
#endif
SI T FN(rnd)(T x, int rm) {
    switch (rm) {
    case 0: return SIMD_RINT(x);
    case 1: return __builtin_elementwise_ceil(x);
    case 2: return __builtin_elementwise_floor(x);
    case 3: return __builtin_elementwise_trunc(x);
    default: return SIMD_RNDA(x);
    }
}
SI T FN(frint)(Cpu *c, T x, int rm) {
    x = FN(fzd)(c, x);
    if (rm >= 5) rm = (int)((c->fpcr >> 22) & 3);
    T r = FN(rnd)(x, rm);
    if (__builtin_expect(r != r, 0)) r = FN(nan1)(c, x);
    return r;
}
SI VT FN(vfrint)(Cpu *c, VT x, int rm) {
    x = FN(vfzd)(c, x);
    if (rm >= 5) rm = (int)((c->fpcr >> 22) & 3);
    VT r;
    switch (rm) {
    case 0: r = SIMD_RINT(x); break;
    case 1: r = __builtin_elementwise_ceil(x); break;
    case 2: r = __builtin_elementwise_floor(x); break;
    case 3: r = __builtin_elementwise_trunc(x); break;
    default: r = SIMD_VRNDA(x); break;
    }
    if (__builtin_expect(__builtin_reduce_or(r != r) != 0, 0))
        for (int i = 0; i < NL; i++)
            if (r[i] != r[i]) r[i] = FN(nan1)(c, x[i]);
    return r;
}

// ---- FP -> integer (FCVT[NPMZA][SU], fixed point): saturating, NaN -> 0. ib = 32/64.
SI uint64_t FN(toint)(Cpu *c, T x, int rm, int fbits, int ib, int uns) {
    x = FN(fzd)(c, x);
    if (fbits) x = x * (T)(1ull << (fbits - 1)) * K(2);
    T r = FN(rnd)(x, rm);
    if (r != r) return 0;
    if (uns) {
        if (r <= K(0)) return 0;
        if (ib == 32) return r >= K(4294967296.0) ? 0xffffffffull : (uint32_t)r;
        return r >= K(18446744073709551616.0) ? ~0ull : (uint64_t)r;
    }
    if (ib == 32) return r >= K(2147483648.0) ? 0x7fffffffull : r < K(-2147483648.0) ? 0x80000000ull : (uint32_t)(int32_t)r;
    return r >= K(9223372036854775808.0) ? 0x7fffffffffffffffull : r < K(-9223372036854775808.0) ? 0x8000000000000000ull
                                                                                              : (uint64_t)(int64_t)r;
}

// ---- integer -> FP (SCVTF/UCVTF, fixed point), rounded in the FPCR mode
SI T FN(fromint_slow_b)(Cpu *c, uint64_t v, int ib, int uns, int fbits) {
#pragma STDC FENV_ACCESS ON
    int old = fegetround();
    fesetround(simd_fe_mode(c->fpcr));
    volatile uint64_t vv = v;
    volatile T r;
    if (uns) r = ib == 32 ? (T)(uint32_t)vv : (T)vv;
    else r = ib == 32 ? (T)(int32_t)vv : (T)(int64_t)vv;
    fesetround(old);
    T x = r;
    if (fbits) x = x / (T)(1ull << (fbits - 1)) / K(2);
    return x;
}
SN T FN(fromint_slow_v)(uint64_t fpcr, uint64_t v, int ib, int uns, int fbits) { SIMD_COLD_CPU(fpcr); return FN(fromint_slow_b)(&cc, v, ib, uns, fbits); }
SI T FN(fromint_slow)(Cpu *c, uint64_t v, int ib, int uns, int fbits) { return FN(fromint_slow_v)(c->fpcr, v, ib, uns, fbits); }
SI T FN(fromint)(Cpu *c, uint64_t v, int ib, int uns, int fbits) {
    if (__builtin_expect(SIMD_RMODE(c), 0)) return FN(fromint_slow)(c, v, ib, uns, fbits);
    T r;
    if (uns) r = ib == 32 ? (T)(uint32_t)v : (T)v;
    else r = ib == 32 ? (T)(int32_t)v : (T)(int64_t)v;
#ifdef SIMD_FPCR_HOST
    // the compiler's unsigned sequence gives -0 for 0 when rounding toward -inf; an unsigned result is never negative
    // (opaque first: the compiler would drop the abs of an unsigned conversion as a no-op)
    if (uns) r = __builtin_elementwise_abs(SIMD_OPQ(r));
#endif
    if (fbits) r = r / (T)(1ull << (fbits - 1)) / K(2);
    return r;
}

// ---- reciprocal estimates (bit-exact ARMv8.0 pseudocode)
SI T FN(recpe)(Cpu *c, T a) {
    U x = FN(fb)(FN(fz)(c, a)), s = x & SGN;
    if (FN(isnan)(x)) return FN(nan1)(c, a);
    if (FN(isinf)(x)) return FN(fv)(s);
    if (FN(iszero)(x)) return FN(fv)(s | EXPM);
    U mag = x & ~SGN;
    if (mag < ((U)1 << (MB - 2))) { // |x| < 2^(emin - 2): result overflows
        int rm = (c->fpcr >> 22) & 3;
        int inf = rm == 0 || (rm == 1 && !s) || (rm == 2 && s);
        return FN(fv)(s | (inf ? EXPM : EXPM - 1));
    }
    int64_t e = (int64_t)(mag >> MB);
    U frac = mag & (((U)1 << MB) - 1);
    if ((c->fpcr & FPCR_FZ) && e >= (int64_t)((1 << EB) - 3)) return FN(fv)(s); // result would be tiny
    if (e == 0) {
        if (!(frac >> (MB - 1))) e = -1, frac = (frac << 2) & (((U)1 << MB) - 1);
        else frac = (frac << 1) & (((U)1 << MB) - 1);
    }
    int scaled = 256 | (int)(frac >> (MB - 8));
    int64_t re = (int64_t)((1 << EB) - 3) - e;
    U est = (U)simd_recip_tab[scaled - 256]; // 8 fraction bits
    U f = est << (MB - 8);
    if (re == 0) f = (f >> 1) | ((U)1 << (MB - 1));
    else if (re == -1) f = (f >> 2) | ((U)1 << (MB - 2)), re = 0;
    return FN(fv)(s | ((U)re << MB) | f);
}
SI T FN(rsqrte)(Cpu *c, T a) {
    U x = FN(fb)(FN(fz)(c, a)), s = x & SGN;
    if (FN(isnan)(x)) return FN(nan1)(c, a);
    if (FN(iszero)(x)) return FN(fv)(s | EXPM);
    if (s) return FN(fv)(DNAN);
    if (FN(isinf)(x)) return K(0);
    int64_t e = (int64_t)(x >> MB);
    U frac = x & (((U)1 << MB) - 1);
    if (e == 0) {
        while (!(frac >> (MB - 1))) frac <<= 1, e--;
        frac = (frac << 1) & (((U)1 << MB) - 1);
    }
    int scaled = (e & 1) ? 128 | (int)(frac >> (MB - 7)) : 256 | (int)(frac >> (MB - 8));
    int64_t re = ((int64_t)(3 * ((1 << (EB - 1)) - 1) - 1) - e) / 2; // (380 - e) / 2, (3068 - e) / 2
    U est = (U)simd_rsqrt_tab[scaled - 128];
    return FN(fv)(((U)re << MB) | (est << (MB - 8)));
}
SI T FN(recpx)(Cpu *c, T a) {
    U x = FN(fb)(FN(fz)(c, a)), s = x & SGN;
    if (FN(isnan)(x)) return FN(nan1)(c, a);
    if (!(x & EXPM)) return FN(fv)(s | (EXPM - MINN));
    return FN(fv)(s | (~x & EXPM));
}

#undef FN
#undef SGN
#undef EXPM
#undef QB
#undef DNAN
#undef MINN
#undef VK
#undef K
