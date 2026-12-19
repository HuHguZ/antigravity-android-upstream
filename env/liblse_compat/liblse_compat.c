#define _GNU_SOURCE
#include <signal.h>
#include <ucontext.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <dlfcn.h>

#ifndef HWCAP_ATOMICS
#define HWCAP_ATOMICS  (1UL << 8)
#endif
#ifndef HWCAP_ASIMDRDM
#define HWCAP_ASIMDRDM (1UL << 12)
#endif
#ifndef HWCAP_FCMA
#define HWCAP_FCMA     (1UL << 14)
#endif
#ifndef HWCAP_LRCPC
#define HWCAP_LRCPC    (1UL << 15)
#endif
#ifndef HWCAP_ASIMDDP
#define HWCAP_ASIMDDP  (1UL << 20)
#endif
#ifndef HWCAP_ILRCPC
#define HWCAP_ILRCPC   (1UL << 26)
#endif

#define LSE_COMPAT_REQUIRED_HWCAPS \
    (HWCAP_ATOMICS | HWCAP_ASIMDRDM | HWCAP_FCMA | \
     HWCAP_LRCPC | HWCAP_ASIMDDP | HWCAP_ILRCPC)

/* Linux kernel sigaction structure for AArch64 rt_sigaction syscall (134) */
struct kernel_sigaction {
    void (*k_handler)(int, siginfo_t *, void *);
    unsigned long sa_flags;
    void (*sa_restorer)(void);
    unsigned long sa_mask;
};

#ifndef FPSIMD_MAGIC
#define FPSIMD_MAGIC 0x46508001
#endif

struct _aarch64_ctx_local {
    uint32_t magic;
    uint32_t size;
};

struct fpsimd_ctx_local {
    struct _aarch64_ctx_local head;
    uint32_t fpsr;
    uint32_t fpcr;
    __uint128_t vregs[32];
};

static struct fpsimd_ctx_local *get_fpsimd_ctx(ucontext_t *uc) {
    uint8_t *p = (uint8_t *)uc->uc_mcontext.__reserved;
    while (p < (uint8_t *)uc->uc_mcontext.__reserved + sizeof(uc->uc_mcontext.__reserved) - sizeof(struct _aarch64_ctx_local)) {
        struct _aarch64_ctx_local *ctx = (struct _aarch64_ctx_local *)p;
        if (ctx->magic == FPSIMD_MAGIC) {
            return (struct fpsimd_ctx_local *)p;
        }
        if (ctx->size == 0) break;
        p += ctx->size;
    }
    return NULL;
}

static struct sigaction old_sigill_act;
static bool lse_handler_installed = false;
static unsigned long detected_hwcap = 0;
static uintptr_t lse_page_size = 4096;

#define MAX_STUB_SLABS 64
#define STUB_SLAB_SIZE 65536

struct stub_slab {
    uintptr_t base;
    size_t used;
    size_t cap;
};

static struct stub_slab stub_slabs[MAX_STUB_SLABS];
static unsigned num_stub_slabs = 0;
static volatile int patch_lock = 0;

static inline void patch_lock_acquire(void) {
    while (__atomic_exchange_n(&patch_lock, 1, __ATOMIC_ACQUIRE) != 0) {
        __asm__ volatile("yield" ::: "memory");
    }
}

static inline void patch_lock_release(void) {
    __atomic_store_n(&patch_lock, 0, __ATOMIC_RELEASE);
}

static inline bool in_b_range(uintptr_t from, uintptr_t to) {
    int64_t diff = (int64_t)(to - from);
    return ((diff & 3) == 0) && (diff >= -(1LL << 27)) && (diff < (1LL << 27));
}

static inline bool enc_b(uintptr_t from, uintptr_t to, uint32_t *out) {
    if (!in_b_range(from, to)) {
        return false;
    }
    int64_t diff = (int64_t)(to - from);
    *out = 0x14000000U | (((uint32_t)(diff >> 2)) & 0x03FFFFFFU);
    return true;
}

static inline uint32_t enc_b_cond(uint32_t cond, int32_t insn_off) {
    return 0x54000000U | (((uint32_t)insn_off & 0x7FFFFU) << 5) | (cond & 0xFU);
}

static inline uint32_t enc_cbnz_w(unsigned rt, int32_t insn_off) {
    return 0x35000000U | (((uint32_t)insn_off & 0x7FFFFU) << 5) | (rt & 0x1FU);
}

static inline uint32_t enc_ldar(unsigned sz, unsigned rn, unsigned rt) {
    return (sz << 30) | 0x08DFFC00U | (rn << 5) | rt;
}

static inline uint32_t enc_ldxr(unsigned sz, bool acq, unsigned rn, unsigned rt) {
    return (sz << 30) | (acq ? 0x085FFC00U : 0x085F7C00U) | (rn << 5) | rt;
}

static inline uint32_t enc_stxr(unsigned sz, bool rel, unsigned rs_status, unsigned rn, unsigned rt_val) {
    return (sz << 30) | (rel ? 0x0800FC00U : 0x08007C00U) | (rs_status << 16) | (rn << 5) | rt_val;
}

static inline uint32_t enc_stp_pre(unsigned rt1, unsigned rt2, int32_t imm7) {
    return 0xA9800000U | (((uint32_t)imm7 & 0x7FU) << 15) | (rt2 << 10) | (31U << 5) | rt1;
}

static inline uint32_t enc_stp_off(unsigned rt1, unsigned rt2, int32_t imm7) {
    return 0xA9000000U | (((uint32_t)imm7 & 0x7FU) << 15) | (rt2 << 10) | (31U << 5) | rt1;
}

static inline uint32_t enc_ldp_post(unsigned rt1, unsigned rt2, int32_t imm7) {
    return 0xA8C00000U | (((uint32_t)imm7 & 0x7FU) << 15) | (rt2 << 10) | (31U << 5) | rt1;
}

static inline uint32_t enc_ldp_off(unsigned rt1, unsigned rt2, int32_t imm7) {
    return 0xA9400000U | (((uint32_t)imm7 & 0x7FU) << 15) | (rt2 << 10) | (31U << 5) | rt1;
}

static inline uint32_t enc_add_sp_imm(unsigned rd, uint32_t imm12) {
    return 0x91000000U | ((imm12 & 0xFFFU) << 10) | (31U << 5) | rd;
}

static inline uint32_t enc_mov_x(unsigned rd, unsigned rm) {
    return 0xAA0003E0U | (rm << 16) | rd;
}

static inline uint32_t enc_add_reg(bool is64, unsigned rd, unsigned rn, unsigned rm) {
    return (is64 ? 0x8B000000U : 0x0B000000U) | (rm << 16) | (rn << 5) | rd;
}

static inline uint32_t enc_bic_reg(bool is64, unsigned rd, unsigned rn, unsigned rm) {
    return (is64 ? 0x8A200000U : 0x0A200000U) | (rm << 16) | (rn << 5) | rd;
}

static inline uint32_t enc_eor_reg(bool is64, unsigned rd, unsigned rn, unsigned rm) {
    return (is64 ? 0xCA000000U : 0x4A000000U) | (rm << 16) | (rn << 5) | rd;
}

static inline uint32_t enc_orr_reg(bool is64, unsigned rd, unsigned rn, unsigned rm) {
    return (is64 ? 0xAA000000U : 0x2A000000U) | (rm << 16) | (rn << 5) | rd;
}

static inline uint32_t enc_cmp_reg(bool is64, unsigned rn, unsigned rm) {
    return (is64 ? 0xEB00001FU : 0x6B00001FU) | (rm << 16) | (rn << 5);
}

static inline uint32_t enc_csel(bool is64, unsigned rd, unsigned rn, unsigned rm, uint32_t cond) {
    return (is64 ? 0x9A800000U : 0x1A800000U) | (rm << 16) | ((cond & 0xFU) << 12) | (rn << 5) | rd;
}

static inline uint32_t enc_sxt(unsigned sz, unsigned rd, unsigned rn) {
    return 0x13000000U | (((sz == 0) ? 7U : 15U) << 10) | (rn << 5) | rd;
}

static inline uint32_t enc_uxt(unsigned sz, unsigned rd, unsigned rn) {
    return 0x53000000U | (((sz == 0) ? 7U : 15U) << 10) | (rn << 5) | rd;
}

static inline uint32_t enc_mrs_nzcv(unsigned rt) {
    return 0xD53B4200U | (rt & 0x1FU);
}

static inline uint32_t enc_msr_nzcv(unsigned rt) {
    return 0xD51B4200U | (rt & 0x1FU);
}

static void pick_scratch4(unsigned r1, unsigned r2, unsigned r3, unsigned out[4]) {
    unsigned n = 0;
    for (unsigned r = 9; r <= 17 && n < 4; r++) {
        if (r != r1 && r != r2 && r != r3) {
            out[n++] = r;
        }
    }
}

static uintptr_t alloc_stub_near(uintptr_t pc, size_t n_insns) {
    size_t need = n_insns * 4;
    for (unsigned i = 0; i < num_stub_slabs; i++) {
        struct stub_slab *s = &stub_slabs[i];
        if (s->used + need <= s->cap) {
            uintptr_t addr = s->base + s->used;
            if (in_b_range(pc, addr) && in_b_range(addr + need - 4, pc + 4)) {
                s->used += need;
                return addr;
            }
        }
    }

    if (num_stub_slabs >= MAX_STUB_SLABS) {
        return 0;
    }

    static const int64_t offsets[] = {
        -0x00100000LL,  0x00100000LL,
        -0x00200000LL,  0x00200000LL,
        -0x00400000LL,  0x00400000LL,
        -0x00800000LL,  0x00800000LL,
        -0x01000000LL,  0x01000000LL,
        -0x02000000LL,  0x02000000LL,
        -0x04000000LL,  0x04000000LL,
        -0x06000000LL,  0x06000000LL,
        -0x07800000LL,  0x07800000LL
    };

    uintptr_t pc_page = pc & ~(lse_page_size - 1);
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
        int64_t hint_val = (int64_t)pc_page + offsets[i];
        if (hint_val <= 0) {
            continue;
        }
        uintptr_t hint = (uintptr_t)hint_val & ~(lse_page_size - 1);
        void *p = mmap((void *)hint, STUB_SLAB_SIZE,
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) {
            return 0; // RWX anonymous mapping unavailable; fall back to emulate_*
        }
        uintptr_t base = (uintptr_t)p;
        if (in_b_range(pc, base) && in_b_range(base + STUB_SLAB_SIZE - 4, pc + 4)) {
            struct stub_slab *s = &stub_slabs[num_stub_slabs++];
            s->base = base;
            s->used = need;
            s->cap = STUB_SLAB_SIZE;
            return base;
        }
        munmap(p, STUB_SLAB_SIZE);
    }

    return 0;
}

static size_t build_rewrite_stub(uint32_t insn, uint32_t buf[24]) {
    unsigned sz = (insn >> 30) & 3;
    bool is64 = (sz == 3);
    size_t n = 0;

    // Pattern 1: LDADD/LDCLR/LDEOR/LDSET/LDSMAX/LDSMIN/LDUMAX/LDUMIN/SWP
    if (((insn >> 24) & 0x3F) == 0x38 && ((insn >> 21) & 1) == 1 && ((insn >> 10) & 3) == 0) {
        bool acq = ((insn >> 23) & 1) != 0;
        bool rel = ((insn >> 22) & 1) != 0;
        unsigned rs = (insn >> 16) & 0x1F;
        unsigned rn = (insn >> 5) & 0x1F;
        unsigned rt = insn & 0x1F;
        unsigned op_bits = (insn >> 12) & 0xF;
        if (op_bits > 8) {
            return 0;
        }
        bool needs_nzcv = (op_bits >= 4 && op_bits <= 7);
        if (needs_nzcv && rn == 31) {
            return 0; // Fall back for rare SP-based min/max atomics
        }

        unsigned s[4];
        pick_scratch4(rs, rn, rt, s);
        unsigned s0 = s[0], s1 = s[1], s2 = s[2], s3 = s[3];

        buf[n++] = enc_stp_pre(s0, s1, -4); // sp -= 32
        buf[n++] = enc_stp_off(s2, s3, 2);  // [sp+16]

        unsigned base = rn;
        if (rn == 31) {
            buf[n++] = enc_add_sp_imm(s3, 32);
            base = s3;
        } else if (needs_nzcv) {
            buf[n++] = enc_mrs_nzcv(s3);
        }

        size_t loop_idx = n;
        buf[n++] = enc_ldxr(sz, acq, base, s0);

        if (op_bits == 0) {
            buf[n++] = enc_add_reg(is64, s1, s0, rs);
            buf[n++] = enc_stxr(sz, rel, s2, base, s1);
        } else if (op_bits == 1) {
            buf[n++] = enc_bic_reg(is64, s1, s0, rs);
            buf[n++] = enc_stxr(sz, rel, s2, base, s1);
        } else if (op_bits == 2) {
            buf[n++] = enc_eor_reg(is64, s1, s0, rs);
            buf[n++] = enc_stxr(sz, rel, s2, base, s1);
        } else if (op_bits == 3) {
            buf[n++] = enc_orr_reg(is64, s1, s0, rs);
            buf[n++] = enc_stxr(sz, rel, s2, base, s1);
        } else if (op_bits == 8) {
            buf[n++] = enc_stxr(sz, rel, s2, base, rs);
        } else {
            uint32_t cond = (op_bits == 4) ? 0xCU : /* GT (signed max) */
                            (op_bits == 5) ? 0xBU : /* LT (signed min) */
                            (op_bits == 6) ? 0x8U : /* HI (unsigned max) */
                                             0x3U;  /* LO (unsigned min) */
            bool is_signed = (op_bits == 4 || op_bits == 5);
            if (sz < 2) {
                if (is_signed) {
                    buf[n++] = enc_sxt(sz, s2, s0);
                    buf[n++] = enc_sxt(sz, s1, rs);
                    buf[n++] = enc_cmp_reg(false, s2, s1);
                    buf[n++] = enc_csel(false, s1, s2, s1, cond);
                } else {
                    buf[n++] = enc_uxt(sz, s1, rs);
                    buf[n++] = enc_cmp_reg(false, s0, s1);
                    buf[n++] = enc_csel(false, s1, s0, s1, cond);
                }
            } else {
                buf[n++] = enc_cmp_reg(is64, s0, rs);
                buf[n++] = enc_csel(is64, s1, s0, rs, cond);
            }
            buf[n++] = enc_stxr(sz, rel, s2, base, s1);
        }

        size_t cbnz_idx = n;
        buf[n++] = enc_cbnz_w(s2, (int32_t)(loop_idx - cbnz_idx));

        if (rt != 31) {
            buf[n++] = enc_mov_x(rt, s0);
        }
        if (needs_nzcv) {
            buf[n++] = enc_msr_nzcv(s3);
        }
        buf[n++] = enc_ldp_off(s2, s3, 2);
        buf[n++] = enc_ldp_post(s0, s1, 4);
        buf[n++] = 0; // Placeholder for B (pc + 4)
        return n;
    }

    // Pattern 2: CAS, CASA, CASL, CASAL
    if (((insn >> 24) & 0x3F) == 0x08 && ((insn >> 23) & 1) == 1 && ((insn >> 21) & 1) == 1 && ((insn >> 10) & 0x1F) == 0x1F) {
        bool acq = ((insn >> 22) & 1) != 0;
        bool rel = ((insn >> 15) & 1) != 0;
        unsigned rs = (insn >> 16) & 0x1F;
        unsigned rn = (insn >> 5) & 0x1F;
        unsigned rt = insn & 0x1F;
        if (rn == 31) {
            return 0; // Fall back for rare SP-based CAS
        }

        unsigned s[4];
        pick_scratch4(rs, rn, rt, s);
        unsigned s0 = s[0], s1 = s[1], s2 = s[2], s3 = s[3];

        buf[n++] = enc_stp_pre(s0, s1, -4); // sp -= 32
        buf[n++] = enc_stp_off(s2, s3, 2);  // [sp+16]
        buf[n++] = enc_mrs_nzcv(s3);

        size_t loop_idx = n;
        buf[n++] = enc_ldxr(sz, acq, rn, s0);
        if (sz < 2) {
            buf[n++] = enc_uxt(sz, s1, rs);
            buf[n++] = enc_cmp_reg(false, s0, s1);
        } else {
            buf[n++] = enc_cmp_reg(is64, s0, rs);
        }
        size_t bne_idx = n++;
        buf[n++] = enc_stxr(sz, rel, s2, rn, rt);
        size_t cbnz_idx = n;
        buf[n++] = enc_cbnz_w(s2, (int32_t)(loop_idx - cbnz_idx));
        size_t bdone_idx = n++;

        size_t fail_idx = n;
        buf[n++] = 0xD5033F5FU; // clrex

        size_t done_idx = n;
        buf[bne_idx] = enc_b_cond(0x1U, (int32_t)(fail_idx - bne_idx)); // b.ne fail
        buf[bdone_idx] = 0x14000000U | ((uint32_t)(done_idx - bdone_idx) & 0x03FFFFFFU);

        if (rs != 31) {
            buf[n++] = enc_mov_x(rs, s0);
        }
        buf[n++] = enc_msr_nzcv(s3);
        buf[n++] = enc_ldp_off(s2, s3, 2);
        buf[n++] = enc_ldp_post(s0, s1, 4);
        buf[n++] = 0; // Placeholder for B (pc + 4)
        return n;
    }

    return 0;
}

static bool try_rewrite_insn(uintptr_t pc, uint32_t insn) {
    // Tier A: LDAPR* -> single-instruction in-place LDAR* (zero stub, zero branch)
    if ((insn & 0x3FFFFC00U) == 0x38BFC000U) {
        unsigned sz = (insn >> 30) & 3;
        unsigned rn = (insn >> 5) & 0x1F;
        unsigned rt = insn & 0x1F;
        uint32_t ldar_insn = enc_ldar(sz, rn, rt);
        uintptr_t page = pc & ~(lse_page_size - 1);

        patch_lock_acquire();
        if (*(volatile uint32_t *)pc != insn) {
            patch_lock_release();
            __asm__ volatile("isb" ::: "memory");
            return true;
        }
        if (mprotect((void *)page, lse_page_size, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
            patch_lock_release();
            return false;
        }
        __atomic_store_n((uint32_t *)pc, ldar_insn, __ATOMIC_RELEASE);
        __builtin___clear_cache((char *)pc, (char *)pc + 4);
        mprotect((void *)page, lse_page_size, PROT_READ | PROT_EXEC);
        patch_lock_release();
        return true;
    }

    // Tier B: Per-PC native ldxr/stxr stub via B stub (+/-128 MiB)
    uint32_t buf[24];
    size_t n = build_rewrite_stub(insn, buf);
    if (n == 0) {
        return false;
    }

    uintptr_t page = pc & ~(lse_page_size - 1);
    patch_lock_acquire();
    if (*(volatile uint32_t *)pc != insn) {
        patch_lock_release();
        __asm__ volatile("isb" ::: "memory");
        return true;
    }
    if (mprotect((void *)page, lse_page_size, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        patch_lock_release();
        return false;
    }

    uintptr_t stub_addr = alloc_stub_near(pc, n);
    uint32_t branch_insn = 0;
    if (!stub_addr
        || !enc_b(stub_addr + (n - 1) * 4, pc + 4, &buf[n - 1])
        || !enc_b(pc, stub_addr, &branch_insn)) {
        mprotect((void *)page, lse_page_size, PROT_READ | PROT_EXEC);
        patch_lock_release();
        return false;
    }

    memcpy((void *)stub_addr, buf, n * 4);
    __builtin___clear_cache((char *)stub_addr, (char *)(stub_addr + n * 4));
    __atomic_store_n((uint32_t *)pc, branch_insn, __ATOMIC_RELEASE);
    __builtin___clear_cache((char *)pc, (char *)pc + 4);
    mprotect((void *)page, lse_page_size, PROT_READ | PROT_EXEC);
    patch_lock_release();
    return true;
}

static void log_raw(const char *s) {
    const char *p = s;
    while (*p) p++;
    write(2, s, (size_t)(p - s));
}

static void log_hex(uint64_t val) {
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 15; i >= 0; i--) {
        int nib = (int)((val >> (i * 4)) & 0xF);
        buf[2 + (15 - i)] = (char)((nib < 10) ? ('0' + nib) : ('a' + nib - 10));
    }
    buf[18] = '\0';
    write(2, buf, 18);
}

static int raw_rt_sigaction(int sig, const struct kernel_sigaction *act, struct kernel_sigaction *oact) {
    register long x0 __asm__("x0") = sig;
    register long x1 __asm__("x1") = (long)act;
    register long x2 __asm__("x2") = (long)oact;
    register long x3 __asm__("x3") = 8; /* sizeof(kernel_sigset_t) on arm64 */
    register long x8 __asm__("x8") = 134; /* __NR_rt_sigaction */
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x8) : "memory");
    return (int)x0;
}

static inline uint64_t get_reg(const ucontext_t *uc, unsigned reg, bool is_sp) {
    if (reg == 31) {
        return is_sp ? uc->uc_mcontext.sp : 0ULL;
    }
    return uc->uc_mcontext.regs[reg];
}

static inline void set_reg(ucontext_t *uc, unsigned reg, uint64_t val, unsigned sz) {
    if (reg == 31) {
        return; // Writes to WZR/XZR are discarded
    }
    if (sz == 0) {
        uc->uc_mcontext.regs[reg] = (uint64_t)(uint8_t)val;
    } else if (sz == 1) {
        uc->uc_mcontext.regs[reg] = (uint64_t)(uint16_t)val;
    } else if (sz == 2) {
        uc->uc_mcontext.regs[reg] = (uint64_t)(uint32_t)val;
    } else {
        uc->uc_mcontext.regs[reg] = val;
    }
}

#define EMULATE_OP_ORD(ptr_type, s_type, ptr, s_val, opc, old_out, ORD) do { \
    ptr_type *p = (ptr_type *)(ptr); \
    ptr_type s = (ptr_type)(s_val); \
    ptr_type old; \
    switch (opc) { \
        case 0: /* LDADD / STADD */ \
            old = __atomic_fetch_add(p, s, ORD); \
            break; \
        case 1: /* LDCLR / STCLR */ \
            old = __atomic_fetch_and(p, ~s, ORD); \
            break; \
        case 2: /* LDEOR / STEOR */ \
            old = __atomic_fetch_xor(p, s, ORD); \
            break; \
        case 3: /* LDSET / STSET */ \
            old = __atomic_fetch_or(p, s, ORD); \
            break; \
        case 4: { /* LDSMAX / STSMAX (signed) */ \
            ptr_type cur = __atomic_load_n(p, __ATOMIC_RELAXED); \
            while (1) { \
                ptr_type des = ((s_type)cur > (s_type)s) ? cur : s; \
                if (__atomic_compare_exchange_n(p, &cur, des, true, ORD, __ATOMIC_RELAXED)) { \
                    old = cur; \
                    break; \
                } \
            } \
            break; \
        } \
        case 5: { /* LDSMIN / STSMIN (signed) */ \
            ptr_type cur = __atomic_load_n(p, __ATOMIC_RELAXED); \
            while (1) { \
                ptr_type des = ((s_type)cur < (s_type)s) ? cur : s; \
                if (__atomic_compare_exchange_n(p, &cur, des, true, ORD, __ATOMIC_RELAXED)) { \
                    old = cur; \
                    break; \
                } \
            } \
            break; \
        } \
        case 6: { /* LDUMAX / STUMAX (unsigned) */ \
            ptr_type cur = __atomic_load_n(p, __ATOMIC_RELAXED); \
            while (1) { \
                ptr_type des = (cur > s) ? cur : s; \
                if (__atomic_compare_exchange_n(p, &cur, des, true, ORD, __ATOMIC_RELAXED)) { \
                    old = cur; \
                    break; \
                } \
            } \
            break; \
        } \
        case 7: { /* LDUMIN / STUMIN (unsigned) */ \
            ptr_type cur = __atomic_load_n(p, __ATOMIC_RELAXED); \
            while (1) { \
                ptr_type des = (cur < s) ? cur : s; \
                if (__atomic_compare_exchange_n(p, &cur, des, true, ORD, __ATOMIC_RELAXED)) { \
                    old = cur; \
                    break; \
                } \
            } \
            break; \
        } \
        case 8: /* SWP */ \
            old = __atomic_exchange_n(p, s, ORD); \
            break; \
        default: \
            return false; \
    } \
    *(old_out) = (uint64_t)old; \
} while (0)

#define EMULATE_OP(ptr_type, s_type, ptr, s_val, opc, old_out, acq, rel) do { \
    if ((acq) && (rel)) { \
        EMULATE_OP_ORD(ptr_type, s_type, ptr, s_val, opc, old_out, __ATOMIC_ACQ_REL); \
    } else if (acq) { \
        EMULATE_OP_ORD(ptr_type, s_type, ptr, s_val, opc, old_out, __ATOMIC_ACQUIRE); \
    } else if (rel) { \
        EMULATE_OP_ORD(ptr_type, s_type, ptr, s_val, opc, old_out, __ATOMIC_RELEASE); \
    } else { \
        EMULATE_OP_ORD(ptr_type, s_type, ptr, s_val, opc, old_out, __ATOMIC_RELAXED); \
    } \
} while (0)

#define EMULATE_CAS(ptr_type, ptr, compare_val, new_val, old_out, acq, rel) do { \
    ptr_type *p = (ptr_type *)(ptr); \
    ptr_type expected = (ptr_type)(compare_val); \
    ptr_type desired = (ptr_type)(new_val); \
    if ((acq) && (rel)) { \
        __atomic_compare_exchange_n(p, &expected, desired, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE); \
    } else if (acq) { \
        __atomic_compare_exchange_n(p, &expected, desired, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE); \
    } else if (rel) { \
        __atomic_compare_exchange_n(p, &expected, desired, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED); \
    } else { \
        __atomic_compare_exchange_n(p, &expected, desired, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED); \
    } \
    *(old_out) = (uint64_t)expected; \
} while (0)

static bool emulate_lse(ucontext_t *uc, uint32_t insn) {
    unsigned sz = (insn >> 30) & 3;

    // Pattern 0: Load-Acquire RCpc (LDAPR, LDAPRB, LDAPRH) [ARMv8.3-A / FEAT_LRCPC]
    // Mask: 0x3FFFFC00 == 0x38BFC000 (e.g. ldaprb w8, [x8] -> 0x38bfc108)
    if ((insn & 0x3FFFFC00) == 0x38BFC000) {
        unsigned rn = (insn >> 5) & 0x1F;
        unsigned rt = insn & 0x1F;
        uintptr_t addr = (uintptr_t)get_reg(uc, rn, true);
        uint64_t val = 0;

        switch (sz) {
            case 0: val = *(const volatile uint8_t *)addr; break;
            case 1: val = *(const volatile uint16_t *)addr; break;
            case 2: val = *(const volatile uint32_t *)addr; break;
            case 3: val = *(const volatile uint64_t *)addr; break;
        }

        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (rt != 31) {
            set_reg(uc, rt, val, sz);
        }
        return true;
    }

    // Pattern 1: Atomic memory operations (LDADD, LDCLR, LDEOR, LDSET, SWP, LDSMAX, LDSMIN, LDUMAX, LDUMIN)
    // Bits 29..24 = 111000 (0x38), Bit 21 = 1, Bits 11..10 = 00
    if (((insn >> 24) & 0x3F) == 0x38 && ((insn >> 21) & 1) == 1 && ((insn >> 10) & 3) == 0) {
        bool acq = ((insn >> 23) & 1) != 0;
        bool rel = ((insn >> 22) & 1) != 0;
        unsigned rs = (insn >> 16) & 0x1F;
        unsigned rn = (insn >> 5) & 0x1F;
        unsigned rt = insn & 0x1F;
        unsigned op_bits = (insn >> 12) & 0xF;

        uintptr_t addr = (uintptr_t)get_reg(uc, rn, true);
        uint64_t s_val = get_reg(uc, rs, false);
        uint64_t old_val = 0;

        switch (sz) {
            case 0:
                EMULATE_OP(uint8_t, int8_t, addr, s_val, op_bits, &old_val, acq, rel);
                break;
            case 1:
                EMULATE_OP(uint16_t, int16_t, addr, s_val, op_bits, &old_val, acq, rel);
                break;
            case 2:
                EMULATE_OP(uint32_t, int32_t, addr, s_val, op_bits, &old_val, acq, rel);
                break;
            case 3:
                EMULATE_OP(uint64_t, int64_t, addr, s_val, op_bits, &old_val, acq, rel);
                break;
            default:
                return false;
        }

        if (rt != 31) {
            set_reg(uc, rt, old_val, sz);
        }
        return true;
    }

    // Pattern 2: Compare and Swap (CAS, CASA, CASL, CASAL)
    // Bits 29..24 = 001000 (0x08), Bit 23 = 1, Bit 21 = 1, Bits 14..10 = 11111 (0x1F)
    if (((insn >> 24) & 0x3F) == 0x08 && ((insn >> 23) & 1) == 1 && ((insn >> 21) & 1) == 1 && ((insn >> 10) & 0x1F) == 0x1F) {
        bool acq = ((insn >> 22) & 1) != 0; // L bit (Acquire)
        bool rel = ((insn >> 15) & 1) != 0; // o0 bit (Release)
        unsigned rs = (insn >> 16) & 0x1F; // compare value & destination for old value
        unsigned rn = (insn >> 5) & 0x1F;  // memory address
        unsigned rt = insn & 0x1F;         // new value to store

        uintptr_t addr = (uintptr_t)get_reg(uc, rn, true);
        uint64_t compare_val = get_reg(uc, rs, false);
        uint64_t new_val = get_reg(uc, rt, false);
        uint64_t old_val = 0;

        switch (sz) {
            case 0:
                EMULATE_CAS(uint8_t, addr, compare_val, new_val, &old_val, acq, rel);
                break;
            case 1:
                EMULATE_CAS(uint16_t, addr, compare_val, new_val, &old_val, acq, rel);
                break;
            case 2:
                EMULATE_CAS(uint32_t, addr, compare_val, new_val, &old_val, acq, rel);
                break;
            case 3:
                EMULATE_CAS(uint64_t, addr, compare_val, new_val, &old_val, acq, rel);
                break;
            default:
                return false;
        }

        if (rs != 31) {
            set_reg(uc, rs, old_val, sz);
        }
        return true;
    }

    // Pattern 3: Compare and Swap Pair (CASP, CASPA, CASPL, CASPAL)
    // Bits 29..24 = 001000 (0x08), Bit 23 = 0, Bit 21 = 1, Bits 14..10 = 11111 (0x1F)
    if (((insn >> 24) & 0x3F) == 0x08 && ((insn >> 23) & 1) == 0 && ((insn >> 21) & 1) == 1 && ((insn >> 10) & 0x1F) == 0x1F) {
        bool acq = ((insn >> 22) & 1) != 0; // L bit (Acquire)
        bool rel = ((insn >> 15) & 1) != 0; // o0 bit (Release)
        unsigned rs = ((insn >> 16) & 0x1F) & ~1U; // even register
        unsigned rn = (insn >> 5) & 0x1F;
        unsigned rt = (insn & 0x1F) & ~1U;         // even register

        uintptr_t addr = (uintptr_t)get_reg(uc, rn, true);
        unsigned bit30 = (insn >> 30) & 1;

        if (bit30 == 0) {
            uint64_t compare_val = (get_reg(uc, rs + 1, false) << 32) | (get_reg(uc, rs, false) & 0xFFFFFFFFULL);
            uint64_t new_val = (get_reg(uc, rt + 1, false) << 32) | (get_reg(uc, rt, false) & 0xFFFFFFFFULL);
            uint64_t old_val = 0;
            EMULATE_CAS(uint64_t, addr, compare_val, new_val, &old_val, acq, rel);
            set_reg(uc, rs, old_val & 0xFFFFFFFFULL, 2);
            set_reg(uc, rs + 1, (old_val >> 32) & 0xFFFFFFFFULL, 2);
            return true;
        } else {
            unsigned __int128 *p = (unsigned __int128 *)addr;
            unsigned __int128 compare_val = (((unsigned __int128)get_reg(uc, rs + 1, false)) << 64) | get_reg(uc, rs, false);
            unsigned __int128 new_val = (((unsigned __int128)get_reg(uc, rt + 1, false)) << 64) | get_reg(uc, rt, false);
            if (acq && rel) {
                __atomic_compare_exchange_n(p, &compare_val, new_val, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
            } else if (acq) {
                __atomic_compare_exchange_n(p, &compare_val, new_val, false, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE);
            } else if (rel) {
                __atomic_compare_exchange_n(p, &compare_val, new_val, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
            } else {
                __atomic_compare_exchange_n(p, &compare_val, new_val, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
            }
            set_reg(uc, rs, (uint64_t)compare_val, 3);
            set_reg(uc, rs + 1, (uint64_t)(compare_val >> 64), 3);
            return true;
        }
    }

    // Pattern 4: RCpc2 unscaled loads and stores (LDAPUR, LDAPURB, LDAPURH, LDAPURSB, LDAPURSH, LDAPURSW, STLUR, STLURB, STLURH) [ARMv8.4-A / FEAT_LRCPC2]
    // Bits 29..24 = 011001 (0x19), Bit 21 = 0, Bits 11..10 = 00
    if (((insn >> 24) & 0x3F) == 0x19 && ((insn >> 21) & 1) == 0 && ((insn >> 10) & 3) == 0) {
        unsigned opc = (insn >> 22) & 3;
        int32_t simm9 = (int32_t)((insn >> 12) & 0x1FF);
        if (simm9 & 0x100) {
            simm9 |= ~0x1FF; // sign-extend 9-bit immediate
        }
        unsigned rn = (insn >> 5) & 0x1F;
        unsigned rt = insn & 0x1F;
        uintptr_t addr = (uintptr_t)(get_reg(uc, rn, true) + (int64_t)simm9);

        if (opc == 0) {
            // STLUR (Store-Release)
            uint64_t s_val = get_reg(uc, rt, false);
            __atomic_thread_fence(__ATOMIC_RELEASE);
            switch (sz) {
                case 0: *(volatile uint8_t *)addr = (uint8_t)s_val; break;
                case 1: *(volatile uint16_t *)addr = (uint16_t)s_val; break;
                case 2: *(volatile uint32_t *)addr = (uint32_t)s_val; break;
                case 3: *(volatile uint64_t *)addr = (uint64_t)s_val; break;
            }
            return true;
        } else if (opc == 1) {
            // LDAPUR (Load-Acquire unsigned)
            uint64_t val = 0;
            switch (sz) {
                case 0: val = *(const volatile uint8_t *)addr; break;
                case 1: val = *(const volatile uint16_t *)addr; break;
                case 2: val = *(const volatile uint32_t *)addr; break;
                case 3: val = *(const volatile uint64_t *)addr; break;
            }
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (rt != 31) {
                set_reg(uc, rt, val, sz);
            }
            return true;
        } else if (opc == 2) {
            // LDAPURSB / LDAPURSH / LDAPURSW (signed 64-bit into Xt)
            uint64_t val = 0;
            switch (sz) {
                case 0: val = (uint64_t)(int64_t)(*(const volatile int8_t *)addr); break;
                case 1: val = (uint64_t)(int64_t)(*(const volatile int16_t *)addr); break;
                case 2: val = (uint64_t)(int64_t)(*(const volatile int32_t *)addr); break;
                default: return false;
            }
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (rt != 31) {
                set_reg(uc, rt, val, 3);
            }
            return true;
        } else if (opc == 3) {
            // LDAPURSB / LDAPURSH (signed 32-bit into Wt)
            uint64_t val = 0;
            switch (sz) {
                case 0: val = (uint64_t)(uint32_t)(int32_t)(*(const volatile int8_t *)addr); break;
                case 1: val = (uint64_t)(uint32_t)(int32_t)(*(const volatile int16_t *)addr); break;
                default: return false;
            }
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (rt != 31) {
                set_reg(uc, rt, val, 2);
            }
            return true;
        }
    }

    return false;
}

static bool emulate_dotprod(ucontext_t *uc, uint32_t insn) {
    bool is_vec = ((insn & 0x9fe0fc00) == 0x0e809400);
    bool is_elem = ((insn & 0x9fc0f400) == 0x0f80e000);
    if (!is_vec && !is_elem) {
        return false;
    }

    struct fpsimd_ctx_local *fpsimd = get_fpsimd_ctx(uc);
    if (!fpsimd) {
        return false;
    }

    unsigned q = (insn >> 30) & 1;
    unsigned u = (insn >> 29) & 1;
    unsigned rm = (insn >> 16) & 0x1F;
    unsigned rn = (insn >> 5) & 0x1F;
    unsigned rd = insn & 0x1F;

    uint8_t vd_copy[16];
    uint8_t vn_copy[16];
    uint8_t vm_copy[16];
    memcpy(vd_copy, (const void *)&fpsimd->vregs[rd], 16);
    memcpy(vn_copy, (const void *)&fpsimd->vregs[rn], 16);
    memcpy(vm_copy, (const void *)&fpsimd->vregs[rm], 16);

    uint32_t *vd32 = (uint32_t *)vd_copy;
    int num_lanes = q ? 4 : 2;

    if (is_vec) {
        for (int i = 0; i < num_lanes; i++) {
            if (u) {
                uint32_t sum = 0;
                for (int k = 0; k < 4; k++) {
                    sum += (uint32_t)vn_copy[4 * i + k] * (uint32_t)vm_copy[4 * i + k];
                }
                vd32[i] += sum;
            } else {
                int32_t sum = 0;
                const int8_t *vn_s = (const int8_t *)vn_copy;
                const int8_t *vm_s = (const int8_t *)vm_copy;
                for (int k = 0; k < 4; k++) {
                    sum += (int32_t)vn_s[4 * i + k] * (int32_t)vm_s[4 * i + k];
                }
                ((int32_t *)vd32)[i] += sum;
            }
        }
    } else {
        unsigned h = (insn >> 11) & 1;
        unsigned l = (insn >> 21) & 1;
        unsigned index = (h << 1) | l;
        int m_offset = (int)(index * 4);

        for (int i = 0; i < num_lanes; i++) {
            if (u) {
                uint32_t sum = 0;
                for (int k = 0; k < 4; k++) {
                    sum += (uint32_t)vn_copy[4 * i + k] * (uint32_t)vm_copy[m_offset + k];
                }
                vd32[i] += sum;
            } else {
                int32_t sum = 0;
                const int8_t *vn_s = (const int8_t *)vn_copy;
                const int8_t *vm_s = (const int8_t *)vm_copy;
                for (int k = 0; k < 4; k++) {
                    sum += (int32_t)vn_s[4 * i + k] * (int32_t)vm_s[m_offset + k];
                }
                ((int32_t *)vd32)[i] += sum;
            }
        }
    }

    if (!q) {
        memset(vd_copy + 8, 0, 8);
    }
    memcpy((void *)&fpsimd->vregs[rd], vd_copy, 16);

    return true;
}

static inline int16_t do_sqrdmlah_h(int16_t src1, int16_t src2, int16_t src3, bool sub) {
    int32_t prod = (int32_t)src1 * (int32_t)src2;
    if (sub) {
        prod = -prod;
    }
    int32_t ret = prod + ((int32_t)src3 << 15) + (1 << 14);
    ret >>= 15;
    if (ret > 32767) return 32767;
    if (ret < -32768) return -32768;
    return (int16_t)ret;
}

static inline int32_t do_sqrdmlah_s(int32_t src1, int32_t src2, int32_t src3, bool sub) {
    __int128 prod = (__int128)src1 * (__int128)src2;
    if (sub) {
        prod = -prod;
    }
    __int128 ret = prod + ((__int128)src3 << 31) + ((__int128)1 << 30);
    ret >>= 31;
    if (ret > 2147483647LL) return 2147483647;
    if (ret < -2147483648LL) return -2147483648LL;
    return (int32_t)ret;
}

static bool emulate_rdm(ucontext_t *uc, uint32_t insn) {
    bool is_vec = ((insn & 0xbf20f400) == 0x2e008400);
    bool is_elem = ((insn & 0xbf00d400) == 0x2f00d000);
    if (!is_vec && !is_elem) {
        return false;
    }

    unsigned sz = (insn >> 22) & 3;
    if (sz != 1 && sz != 2) {
        return false;
    }

    struct fpsimd_ctx_local *fpsimd = get_fpsimd_ctx(uc);
    if (!fpsimd) {
        return false;
    }

    unsigned q = (insn >> 30) & 1;
    unsigned rn = (insn >> 5) & 0x1F;
    unsigned rd = insn & 0x1F;
    bool sub = is_vec ? (((insn >> 11) & 1) != 0) : (((insn >> 13) & 1) != 0);

    uint8_t vd_copy[16];
    uint8_t vn_copy[16];
    memcpy(vd_copy, (const void *)&fpsimd->vregs[rd], 16);
    memcpy(vn_copy, (const void *)&fpsimd->vregs[rn], 16);

    if (sz == 1) {
        int num_lanes = q ? 8 : 4;
        int16_t *vd16 = (int16_t *)vd_copy;
        const int16_t *vn16 = (const int16_t *)vn_copy;

        if (is_vec) {
            unsigned rm = (insn >> 16) & 0x1F;
            uint8_t vm_copy[16];
            memcpy(vm_copy, (const void *)&fpsimd->vregs[rm], 16);
            const int16_t *vm16 = (const int16_t *)vm_copy;
            for (int i = 0; i < num_lanes; i++) {
                vd16[i] = do_sqrdmlah_h(vn16[i], vm16[i], vd16[i], sub);
            }
        } else {
            unsigned rm = (insn >> 16) & 0xF;
            unsigned index = (((insn >> 11) & 1) << 2) | (((insn >> 21) & 1) << 1) | ((insn >> 20) & 1);
            const int16_t *vm16 = (const int16_t *)&fpsimd->vregs[rm];
            int16_t m_elem = vm16[index];
            for (int i = 0; i < num_lanes; i++) {
                vd16[i] = do_sqrdmlah_h(vn16[i], m_elem, vd16[i], sub);
            }
        }
    } else {
        int num_lanes = q ? 4 : 2;
        int32_t *vd32 = (int32_t *)vd_copy;
        const int32_t *vn32 = (const int32_t *)vn_copy;

        if (is_vec) {
            unsigned rm = (insn >> 16) & 0x1F;
            uint8_t vm_copy[16];
            memcpy(vm_copy, (const void *)&fpsimd->vregs[rm], 16);
            const int32_t *vm32 = (const int32_t *)vm_copy;
            for (int i = 0; i < num_lanes; i++) {
                vd32[i] = do_sqrdmlah_s(vn32[i], vm32[i], vd32[i], sub);
            }
        } else {
            unsigned rm = (insn >> 16) & 0x1F;
            unsigned index = (((insn >> 11) & 1) << 1) | ((insn >> 21) & 1);
            const int32_t *vm32 = (const int32_t *)&fpsimd->vregs[rm];
            int32_t m_elem = vm32[index];
            for (int i = 0; i < num_lanes; i++) {
                vd32[i] = do_sqrdmlah_s(vn32[i], m_elem, vd32[i], sub);
            }
        }
    }

    if (!q) {
        memset(vd_copy + 8, 0, 8);
    }
    memcpy((void *)&fpsimd->vregs[rd], vd_copy, 16);
    return true;
}

static bool emulate_fcma(ucontext_t *uc, uint32_t insn) {
    bool is_fcadd = ((insn & 0xbf20ec00) == 0x2e00e400);
    bool is_fcmla_vec = ((insn & 0xbf20e400) == 0x2e00c400);
    bool is_fcmla_elem = ((insn & 0xbf009400) == 0x2f001000);
    if (!is_fcadd && !is_fcmla_vec && !is_fcmla_elem) {
        return false;
    }

    unsigned sz = (insn >> 22) & 3;
    if (sz == 0) return false;
    unsigned q = (insn >> 30) & 1;
    if (sz == 3 && !q) return false;

    struct fpsimd_ctx_local *fpsimd = get_fpsimd_ctx(uc);
    if (!fpsimd) {
        return false;
    }

    unsigned rn = (insn >> 5) & 0x1F;
    unsigned rd = insn & 0x1F;

    uint8_t vd_copy[16];
    uint8_t vn_copy[16];
    memcpy(vd_copy, (const void *)&fpsimd->vregs[rd], 16);
    memcpy(vn_copy, (const void *)&fpsimd->vregs[rn], 16);

    int elements = 0;
    if (sz == 1) elements = q ? 8 : 4;
    else if (sz == 2) elements = q ? 4 : 2;
    else if (sz == 3) elements = 2;

    if (is_fcadd) {
        unsigned rm = (insn >> 16) & 0x1F;
        uint8_t vm_copy[16];
        memcpy(vm_copy, (const void *)&fpsimd->vregs[rm], 16);
        unsigned rot = (insn >> 12) & 1;

        if (sz == 1) {
            _Float16 *d = (_Float16 *)vd_copy;
            const _Float16 *n = (const _Float16 *)vn_copy;
            const _Float16 *m = (const _Float16 *)vm_copy;
            for (int i = 0; i < elements; i += 2) {
                _Float16 e0 = n[i];
                _Float16 e1 = rot ? m[i + 1] : -m[i + 1];
                _Float16 e2 = n[i + 1];
                _Float16 e3 = rot ? -m[i] : m[i];
                d[i] = e0 + e1;
                d[i + 1] = e2 + e3;
            }
        } else if (sz == 2) {
            float *d = (float *)vd_copy;
            const float *n = (const float *)vn_copy;
            const float *m = (const float *)vm_copy;
            for (int i = 0; i < elements; i += 2) {
                float e0 = n[i];
                float e1 = rot ? m[i + 1] : -m[i + 1];
                float e2 = n[i + 1];
                float e3 = rot ? -m[i] : m[i];
                d[i] = e0 + e1;
                d[i + 1] = e2 + e3;
            }
        } else if (sz == 3) {
            double *d = (double *)vd_copy;
            const double *n = (const double *)vn_copy;
            const double *m = (const double *)vm_copy;
            for (int i = 0; i < elements; i += 2) {
                double e0 = n[i];
                double e1 = rot ? m[i + 1] : -m[i + 1];
                double e2 = n[i + 1];
                double e3 = rot ? -m[i] : m[i];
                d[i] = e0 + e1;
                d[i + 1] = e2 + e3;
            }
        }
    } else if (is_fcmla_vec) {
        unsigned rm = (insn >> 16) & 0x1F;
        uint8_t vm_copy[16];
        memcpy(vm_copy, (const void *)&fpsimd->vregs[rm], 16);
        unsigned rot = (insn >> 11) & 3;
        int flip = rot & 1;
        int neg_imag = (rot >> 1) & 1;
        int neg_real = flip ^ neg_imag;

        if (sz == 1) {
            _Float16 *d = (_Float16 *)vd_copy;
            const _Float16 *n = (const _Float16 *)vn_copy;
            const _Float16 *m = (const _Float16 *)vm_copy;
            for (int i = 0; i < elements; i += 2) {
                _Float16 e2 = n[i + flip];
                _Float16 e1 = neg_real ? -m[i + flip] : m[i + flip];
                _Float16 e4 = e2;
                _Float16 e3 = neg_imag ? -m[i + 1 - flip] : m[i + 1 - flip];
                d[i]     += e2 * e1;
                d[i + 1] += e4 * e3;
            }
        } else if (sz == 2) {
            float *d = (float *)vd_copy;
            const float *n = (const float *)vn_copy;
            const float *m = (const float *)vm_copy;
            for (int i = 0; i < elements; i += 2) {
                float e2 = n[i + flip];
                float e1 = neg_real ? -m[i + flip] : m[i + flip];
                float e4 = e2;
                float e3 = neg_imag ? -m[i + 1 - flip] : m[i + 1 - flip];
                d[i]     += e2 * e1;
                d[i + 1] += e4 * e3;
            }
        } else if (sz == 3) {
            double *d = (double *)vd_copy;
            const double *n = (const double *)vn_copy;
            const double *m = (const double *)vm_copy;
            for (int i = 0; i < elements; i += 2) {
                double e2 = n[i + flip];
                double e1 = neg_real ? -m[i + flip] : m[i + flip];
                double e4 = e2;
                double e3 = neg_imag ? -m[i + 1 - flip] : m[i + 1 - flip];
                d[i]     += e2 * e1;
                d[i + 1] += e4 * e3;
            }
        }
    } else { // is_fcmla_elem
        unsigned rot = (insn >> 13) & 3;
        int flip = rot & 1;
        int neg_imag = (rot >> 1) & 1;
        int neg_real = flip ^ neg_imag;

        if (sz == 1) {
            unsigned rm = (insn >> 16) & 0x1F;
            unsigned index = (((insn >> 11) & 1) << 1) | ((insn >> 21) & 1);
            const _Float16 *m = (const _Float16 *)&fpsimd->vregs[rm];
            _Float16 mr = m[2 * index + 0];
            _Float16 mi = m[2 * index + 1];
            _Float16 e1 = (flip ? mi : mr);
            if (neg_real) e1 = -e1;
            _Float16 e3 = (flip ? mr : mi);
            if (neg_imag) e3 = -e3;

            _Float16 *d = (_Float16 *)vd_copy;
            const _Float16 *n = (const _Float16 *)vn_copy;
            for (int i = 0; i < elements; i += 2) {
                _Float16 e2 = n[i + flip];
                d[i]     += e2 * e1;
                d[i + 1] += e2 * e3;
            }
        } else if (sz == 2) {
            unsigned rm = (insn >> 16) & 0x1F;
            unsigned index = (insn >> 11) & 1;
            const float *m = (const float *)&fpsimd->vregs[rm];
            float mr = m[2 * index + 0];
            float mi = m[2 * index + 1];
            float e1 = (flip ? mi : mr);
            if (neg_real) e1 = -e1;
            float e3 = (flip ? mr : mi);
            if (neg_imag) e3 = -e3;

            float *d = (float *)vd_copy;
            const float *n = (const float *)vn_copy;
            for (int i = 0; i < elements; i += 2) {
                float e2 = n[i + flip];
                d[i]     += e2 * e1;
                d[i + 1] += e2 * e3;
            }
        }
    }

    if (!q) {
        memset(vd_copy + 8, 0, 8);
    }
    memcpy((void *)&fpsimd->vregs[rd], vd_copy, 16);
    return true;
}

static void sigill_handler(int sig, siginfo_t *info, void *ucontext) {
    ucontext_t *uc = (ucontext_t *)ucontext;
    uintptr_t pc = uc->uc_mcontext.pc;
    uint32_t insn = *(uint32_t *)pc;

    if (try_rewrite_insn(pc, insn)) {
        return; // Re-execute newly patched instruction (or concurrent patch)
    }

    if (emulate_lse(uc, insn) || emulate_dotprod(uc, insn) || emulate_rdm(uc, insn) || emulate_fcma(uc, insn)) {
        uc->uc_mcontext.pc += 4;
        return;
    }

    log_raw("[lse_compat] FATAL: unhandled SIGILL at PC=");
    log_hex((uint64_t)pc);
    log_raw(" INSN=");
    log_hex((uint64_t)insn);
    log_raw("\n");

    // Pass-through to original handler if not an LSE instruction
    if (old_sigill_act.sa_flags & SA_SIGINFO) {
        if (old_sigill_act.sa_sigaction) {
            old_sigill_act.sa_sigaction(sig, info, ucontext);
            return;
        }
    } else if (old_sigill_act.sa_handler) {
        if (old_sigill_act.sa_handler == SIG_DFL || old_sigill_act.sa_handler == SIG_IGN) {
            signal(SIGILL, old_sigill_act.sa_handler);
            raise(SIGILL);
            return;
        }
        old_sigill_act.sa_handler(sig);
        return;
    }

    signal(SIGILL, SIG_DFL);
    raise(SIGILL);
}

int sigaction(int signum, const struct sigaction *act, struct sigaction *oldact) {
    if (signum == SIGILL && lse_handler_installed) {
        if (oldact) {
            *oldact = old_sigill_act;
        }
        if (act) {
            old_sigill_act = *act;
        }
        return 0; // Keep kernel handler point to sigill_handler
    }

    typedef int (*sigaction_fn)(int, const struct sigaction *, struct sigaction *);
    static sigaction_fn real_sigaction = NULL;
    if (!real_sigaction) {
        real_sigaction = (sigaction_fn)dlsym(RTLD_NEXT, "sigaction");
    }
    if (real_sigaction) {
        return real_sigaction(signum, act, oldact);
    }
    return 0;
}

__attribute__((constructor(101))) static void init_lse_compat(void) {
    long ps = sysconf(_SC_PAGESIZE);
    if (ps > 0) {
        lse_page_size = (uintptr_t)ps;
    }

    detected_hwcap = getauxval(AT_HWCAP);
    if ((detected_hwcap & LSE_COMPAT_REQUIRED_HWCAPS) == LSE_COMPAT_REQUIRED_HWCAPS) {
        lse_handler_installed = false;
        log_raw("[lse_compat] INFO: hardware supports required features; skipping handler\n");
        return;
    }

    log_raw("[lse_compat] INIT: installing kernel SIGILL handler\n");
    lse_handler_installed = true;

    struct kernel_sigaction ksa;
    memset(&ksa, 0, sizeof(ksa));
    ksa.k_handler = sigill_handler;
    ksa.sa_flags = SA_SIGINFO | SA_NODEFER;
    ksa.sa_restorer = NULL;
    ksa.sa_mask = 0;

    struct kernel_sigaction old_ksa;
    memset(&old_ksa, 0, sizeof(old_ksa));

    int ret = raw_rt_sigaction(SIGILL, &ksa, &old_ksa);
    if (ret != 0) {
        log_raw("[lse_compat] ERROR: raw_rt_sigaction failed with code: ");
        log_hex((uint64_t)(int64_t)ret);
        log_raw("\n");
    } else {
        log_raw("[lse_compat] SUCCESS: SIGILL handler active in Linux kernel\n");
    }
}
