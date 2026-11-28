/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "tcg/tcg-op-common.h"

#include "block.h"
#include "guest.h"

enum { PC = 15, LR = 14, RUNNING = UINT32_MAX };

typedef struct DisasContext {
    TCGLabel *exit;
} DisasContext;

struct GuestState {
    uint32_t regs[16];
    uint32_t n, z, c, v;
    uint32_t next_pc;
    uint32_t status;
    uint32_t fault_address;
    uint8_t *ram;
    uint32_t base;
    uint32_t size;
};

#define state(member) offsetof(struct GuestState, member)

static int times_2(DisasContext *s, int n)
{
    return n * 2;
}

static int times_4(DisasContext *s, int n)
{
    return n * 4;
}

#include "guest-decode.inc"

static TCGv_i32 load_state(size_t offset)
{
    TCGv_i32 value = tcg_temp_new_i32();
    tcg_gen_ld_i32(value, tcg_env, offset);
    return value;
}

static void store_state(size_t offset, TCGv_i32 value)
{
    tcg_gen_st_i32(value, tcg_env, offset);
}

static size_t reg_offset(unsigned reg)
{
    return state(regs) + reg * sizeof(uint32_t);
}

static TCGv_i32 reg(unsigned reg)
{
    TCGv_i32 value = load_state(reg_offset(reg));
    if (reg == PC) {
        tcg_gen_addi_i32(value, value, 8);
    }
    return value;
}

static void set_status(enum ctrboot_guest_status status)
{
    store_state(state(status), tcg_constant_i32(status));
}

static void set_nz(TCGv_i32 value)
{
    TCGv_i32 flag = tcg_temp_new_i32();
    tcg_gen_shri_i32(flag, value, 31);
    store_state(state(n), flag);
    tcg_gen_setcondi_i32(TCG_COND_EQ, flag, value, 0);
    store_state(state(z), flag);
}

static TCGv_i32 shift_imm(TCGv_i32 value, unsigned type, unsigned amount,
                          TCGv_i32 *carry)
{
    TCGv_i32 result = tcg_temp_new_i32();
    unsigned carry_bit;

    switch (type) {
    case 0: /* LSL */
        if (amount == 0) {
            return value;
        }
        tcg_gen_shli_i32(result, value, amount);
        carry_bit = 32 - amount;
        break;
    case 1: /* LSR */
        if (amount == 0) {
            tcg_gen_movi_i32(result, 0);
            carry_bit = 31;
        } else {
            tcg_gen_shri_i32(result, value, amount);
            carry_bit = amount - 1;
        }
        break;
    case 2: /* ASR */
        if (amount == 0) {
            amount = 32;
        }
        tcg_gen_sari_i32(result, value, MIN(amount, 31));
        carry_bit = amount - 1;
        break;
    default: /* ROR or RRX */
        if (amount == 0) {
            tcg_gen_shri_i32(result, value, 1);
            tcg_gen_deposit_i32(result, result, load_state(state(c)), 31, 1);
            carry_bit = 0;
        } else {
            tcg_gen_rotli_i32(result, value, 32 - amount);
            carry_bit = amount - 1;
        }
        break;
    }
    if (carry != NULL) {
        *carry = tcg_temp_new_i32();
        tcg_gen_extract_i32(*carry, value, carry_bit, 1);
    }
    return result;
}

static TCGv_i32 shift_reg(TCGv_i32 value, unsigned type, TCGv_i32 amount,
                          TCGv_i32 *carry)
{
    TCGv_i32 zero = tcg_constant_i32(0);
    TCGv_i32 limit = tcg_constant_i32(32);
    TCGv_i32 count = tcg_temp_new_i32();
    TCGv_i32 result = tcg_temp_new_i32();

    tcg_gen_andi_i32(amount, amount, 255);
    tcg_gen_andi_i32(count, amount, 31);
    switch (type) {
    case 0: /* LSL */
        tcg_gen_shl_i32(result, value, count);
        break;
    case 1: /* LSR */
        tcg_gen_shr_i32(result, value, count);
        break;
    case 2: /* ASR */
        tcg_gen_movcond_i32(TCG_COND_GEU, count, amount, limit,
                            tcg_constant_i32(31), count);
        tcg_gen_sar_i32(result, value, count);
        break;
    default: /* ROR */
        tcg_gen_rotr_i32(result, value, count);
        break;
    }

    if (type < 2) {
        tcg_gen_movcond_i32(TCG_COND_GEU, result, amount, limit, zero, result);
    }
    if (carry != NULL) {
        TCGv_i32 flag = tcg_temp_new_i32();

        if (type == 3) {
            tcg_gen_shri_i32(flag, result, 31);
        } else {
            if (type == 0) {
                tcg_gen_neg_i32(count, amount);
            } else {
                tcg_gen_subi_i32(count, amount, 1);
            }
            tcg_gen_andi_i32(count, count, 31);
            if (type == 2) {
                tcg_gen_movcond_i32(TCG_COND_GTU, count, amount, limit,
                                    tcg_constant_i32(31), count);
            }
            tcg_gen_shr_i32(flag, value, count);
            tcg_gen_andi_i32(flag, flag, 1);
            if (type < 2) {
                tcg_gen_movcond_i32(TCG_COND_GTU, flag, amount, limit,
                                    zero, flag);
            }
        }
        *carry = tcg_temp_new_i32();
        tcg_gen_movcond_i32(TCG_COND_EQ, *carry, amount, zero,
                            load_state(state(c)), flag);
    }
    return result;
}

enum DataOp {
    OP_AND, OP_EOR, OP_SUB, OP_RSB, OP_ADD, OP_ADC, OP_SBC, OP_RSC,
    OP_TST, OP_TEQ, OP_CMP, OP_CMN, OP_ORR, OP_MOV, OP_BIC, OP_MVN,
};

static bool arithmetic(enum DataOp op)
{
    return (op >= OP_SUB && op <= OP_RSC) || op == OP_CMP || op == OP_CMN;
}

static void add_with_flags(TCGv_i32 result, TCGv_i32 a, TCGv_i32 b,
                           TCGv_i32 carry, bool flags)
{
    TCGv_i32 zero = tcg_constant_i32(0);
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_i32 partial = tcg_temp_new_i32();

    if (flags) {
        TCGv_i32 v = tcg_temp_new_i32();
        TCGv_i32 sign = tcg_temp_new_i32();
        tcg_gen_add2_i32(partial, high, a, zero, b, zero);
        tcg_gen_add2_i32(result, high, partial, high, carry, zero);
        store_state(state(c), high);
        tcg_gen_xor_i32(v, result, a);
        tcg_gen_eqv_i32(sign, a, b);
        tcg_gen_and_i32(v, v, sign);
        tcg_gen_shri_i32(v, v, 31);
        store_state(state(v), v);
    } else {
        tcg_gen_add_i32(result, a, b);
        tcg_gen_add_i32(result, result, carry);
    }
}

static void data_processing(enum DataOp op, TCGv_i32 a, TCGv_i32 b,
                            TCGv_i32 shifter_carry, unsigned rd, bool flags)
{
    TCGv_i32 value = tcg_temp_new_i32();
    bool test = op >= OP_TST && op <= OP_CMN;

    if (arithmetic(op)) {
        bool subtract = op == OP_SUB || op == OP_CMP || op == OP_RSB ||
                        op == OP_SBC || op == OP_RSC;
        bool carry_in = op == OP_ADC || op == OP_SBC || op == OP_RSC;
        TCGv_i32 carry = carry_in ? load_state(state(c)) :
                                    tcg_constant_i32(subtract);

        if (op == OP_RSB || op == OP_RSC) {
            TCGv_i32 swap = a;
            a = b;
            b = swap;
        }
        if (subtract) {
            TCGv_i32 complement = tcg_temp_new_i32();
            tcg_gen_not_i32(complement, b);
            b = complement;
        }
        add_with_flags(value, a, b, carry, flags);
    } else {
        switch (op) {
        case OP_AND:
        case OP_TST:
            tcg_gen_and_i32(value, a, b);
            break;
        case OP_EOR:
        case OP_TEQ:
            tcg_gen_xor_i32(value, a, b);
            break;
        case OP_ORR:
            tcg_gen_or_i32(value, a, b);
            break;
        case OP_MOV:
            tcg_gen_mov_i32(value, b);
            break;
        case OP_BIC:
            tcg_gen_andc_i32(value, a, b);
            break;
        case OP_MVN:
            tcg_gen_not_i32(value, b);
            break;
        default:
            g_assert_not_reached();
        }
        if (flags && shifter_carry != NULL) {
            store_state(state(c), shifter_carry);
        }
    }

    if (flags) {
        set_nz(value);
    }
    if (!test) {
        store_state(reg_offset(rd), value);
    }
}

static bool data_imm(enum DataOp op, arg_s_rri_rot *a)
{
    uint32_t imm = a->imm;
    TCGv_i32 carry = NULL;

    if (a->rd == PC) {
        return false;
    }
    if (a->rot != 0) {
        imm = (imm >> a->rot) | (imm << (32 - a->rot));
        carry = tcg_constant_i32(imm >> 31);
    }
    data_processing(op, reg(a->rn), tcg_constant_i32(imm), carry, a->rd, a->s);
    return true;
}

static bool data_reg(enum DataOp op, arg_s_rrr_shi *a)
{
    TCGv_i32 carry = NULL, shifted;

    if (a->rd == PC) {
        return false;
    }
    shifted = shift_imm(reg(a->rm), a->shty, a->shim,
                        a->s && !arithmetic(op) ? &carry : NULL);
    data_processing(op, reg(a->rn), shifted, carry, a->rd, a->s);
    return true;
}

static bool data_reg_shift(enum DataOp op, arg_s_rrr_shr *a)
{
    TCGv_i32 carry = NULL, shifted;

    if (a->rd == PC || a->rn == PC || a->rm == PC || a->rs == PC) {
        return false;
    }
    shifted = shift_reg(reg(a->rm), a->shty, reg(a->rs),
                        a->s && !arithmetic(op) ? &carry : NULL);
    data_processing(op, reg(a->rn), shifted, carry, a->rd, a->s);
    return true;
}

#define DATA_OP(name, ri, rr, i)                                         \
    static bool trans_##name##_##ri(DisasContext *s, arg_s_rrr_shi *a)   \
    {                                                                  \
        return data_reg(OP_##name, a);                                  \
    }                                                                  \
    static bool trans_##name##_##rr(DisasContext *s, arg_s_rrr_shr *a)   \
    {                                                                  \
        return data_reg_shift(OP_##name, a);                            \
    }                                                                  \
    static bool trans_##name##_##i(DisasContext *s, arg_s_rri_rot *a)     \
    {                                                                  \
        return data_imm(OP_##name, a);                                  \
    }

DATA_OP(AND, rrri, rrrr, rri)
DATA_OP(EOR, rrri, rrrr, rri)
DATA_OP(SUB, rrri, rrrr, rri)
DATA_OP(RSB, rrri, rrrr, rri)
DATA_OP(ADD, rrri, rrrr, rri)
DATA_OP(ADC, rrri, rrrr, rri)
DATA_OP(SBC, rrri, rrrr, rri)
DATA_OP(RSC, rrri, rrrr, rri)
DATA_OP(TST, xrri, xrrr, xri)
DATA_OP(TEQ, xrri, xrrr, xri)
DATA_OP(CMP, xrri, xrrr, xri)
DATA_OP(CMN, xrri, xrrr, xri)
DATA_OP(ORR, rrri, rrrr, rri)
DATA_OP(MOV, rxri, rxrr, rxi)
DATA_OP(BIC, rrri, rrrr, rri)
DATA_OP(MVN, rxri, rxrr, rxi)

static bool multiply(arg_s_rrrr *a, bool accumulate)
{
    TCGv_i32 result;

    if (a->rd == PC || a->rm == PC || a->rn == PC || a->ra == PC ||
        a->rd == a->rn) {
        return false;
    }
    result = tcg_temp_new_i32();
    tcg_gen_mul_i32(result, reg(a->rn), reg(a->rm));
    if (accumulate) {
        tcg_gen_add_i32(result, result, reg(a->ra));
    }
    if (a->s) {
        set_nz(result);
    }
    store_state(reg_offset(a->rd), result);
    return true;
}

static bool trans_MUL(DisasContext *s, arg_MUL *a)
{
    return multiply(a, false);
}

static bool trans_MLA(DisasContext *s, arg_MLA *a)
{
    return multiply(a, true);
}

static void branch_imm(unsigned offset)
{
    TCGv_i32 target = reg(PC);
    tcg_gen_addi_i32(target, target, offset);
    store_state(state(next_pc), target);
}

static bool trans_B(DisasContext *s, arg_B *a)
{
    branch_imm(a->imm);
    return true;
}

static bool trans_BL(DisasContext *s, arg_BL *a)
{
    store_state(reg_offset(LR), load_state(state(next_pc)));
    branch_imm(a->imm);
    return true;
}

static bool trans_BX(DisasContext *s, arg_BX *a)
{
    TCGv_i32 target = reg(a->rm);
    TCGv_i32 low_bit = tcg_temp_new_i32();
    TCGLabel *arm = gen_new_label();

    tcg_gen_andi_i32(low_bit, target, 1);
    tcg_gen_brcondi_i32(TCG_COND_EQ, low_bit, 0, arm);
    set_status(CTRBOOT_GUEST_UNSUPPORTED);
    tcg_gen_br(s->exit);
    gen_set_label(arm);
    tcg_gen_andi_i32(target, target, ~UINT32_C(3));
    store_state(state(next_pc), target);
    return true;
}

static bool trans_SVC(DisasContext *s, arg_SVC *a)
{
    if (a->imm != 0) {
        return false;
    }
    set_status(CTRBOOT_GUEST_HALTED);
    return true;
}

static TCGv_ptr ram_pointer(DisasContext *s, TCGv_i32 address, unsigned bytes)
{
    TCGLabel *fault = gen_new_label();
    TCGLabel *valid = gen_new_label();
    TCGv_i32 mask = tcg_temp_new_i32();
    TCGv_i32 offset = tcg_temp_new_i32();
    TCGv_i32 size = load_state(state(size));
    TCGv_ptr ptr = tcg_temp_new_ptr();
    TCGv_ptr offset_ptr = tcg_temp_new_ptr();

    tcg_gen_andi_i32(mask, address, bytes - 1);
    tcg_gen_brcondi_i32(TCG_COND_NE, mask, 0, fault);
    tcg_gen_brcondi_i32(TCG_COND_LTU, size, bytes, fault);
    tcg_gen_sub_i32(offset, address, load_state(state(base)));
    tcg_gen_subi_i32(size, size, bytes);
    tcg_gen_brcond_i32(TCG_COND_LEU, offset, size, valid);
    gen_set_label(fault);
    store_state(state(fault_address), address);
    set_status(CTRBOOT_GUEST_MEMORY_FAULT);
    tcg_gen_br(s->exit);

    gen_set_label(valid);
    tcg_gen_ld_ptr(ptr, tcg_env, state(ram));
    tcg_gen_ext_i32_ptr(offset_ptr, offset);
    tcg_gen_add_ptr(ptr, ptr, offset_ptr);
    return ptr;
}

static void transfer(DisasContext *s, TCGv_i32 offset, unsigned rn,
                     unsigned rt, bool pre, bool writeback, bool up,
                     bool load, unsigned bytes, bool sign_extend)
{
    TCGv_i32 base = reg(rn);
    TCGv_i32 modified = tcg_temp_new_i32();
    TCGv_i32 value, byte;
    TCGv_ptr ptr;

    if (up) {
        tcg_gen_add_i32(modified, base, offset);
    } else {
        tcg_gen_sub_i32(modified, base, offset);
    }

    ptr = ram_pointer(s, pre ? modified : base, bytes);
    byte = tcg_temp_new_i32();
    if (load) {
        value = tcg_temp_new_i32();
        tcg_gen_ld8u_i32(value, ptr, 0);
        for (unsigned i = 1; i < bytes; i++) {
            tcg_gen_ld8u_i32(byte, ptr, i);
            tcg_gen_deposit_i32(value, value, byte, 8 * i, 8);
        }
        if (sign_extend) {
            tcg_gen_sextract_i32(value, value, 0, 8 * bytes);
        }
        store_state(reg_offset(rt), value);
    } else {
        value = reg(rt);
        tcg_gen_st8_i32(value, ptr, 0);
        for (unsigned i = 1; i < bytes; i++) {
            tcg_gen_shri_i32(byte, value, 8 * i);
            tcg_gen_st8_i32(byte, ptr, i);
        }
    }
    if (writeback) {
        store_state(reg_offset(rn), modified);
    }
}

static bool valid_transfer(unsigned rn, unsigned rt, bool writeback)
{
    return rt != PC && (!writeback || (rn != PC && rn != rt));
}

#define MEMORY_OP(name, load, bytes, sign)                                   \
    static bool trans_##name##_ri(DisasContext *s, arg_ldst_ri *a)           \
    {                                                                       \
        bool writeback = !a->p || a->w;                                     \
        if (!valid_transfer(a->rn, a->rt, writeback)) {                      \
            return false;                                                   \
        }                                                                   \
        transfer(s, tcg_constant_i32(a->imm), a->rn, a->rt, a->p,            \
                 writeback, a->u, load, bytes, sign);                       \
        return true;                                                        \
    }                                                                       \
    static bool trans_##name##_rr(DisasContext *s, arg_ldst_rr *a)           \
    {                                                                       \
        bool writeback = !a->p || a->w;                                     \
        TCGv_i32 offset;                                                    \
        if (!valid_transfer(a->rn, a->rt, writeback) || a->rm == PC) {       \
            return false;                                                   \
        }                                                                   \
        offset = shift_imm(reg(a->rm), a->shtype, a->shimm, NULL);           \
        transfer(s, offset, a->rn, a->rt, a->p, writeback, a->u,             \
                 load, bytes, sign);                                       \
        return true;                                                        \
    }

MEMORY_OP(STR,   false, 4, false)
MEMORY_OP(STRB,  false, 1, false)
MEMORY_OP(STRH,  false, 2, false)
MEMORY_OP(LDR,   true,  4, false)
MEMORY_OP(LDRB,  true,  1, false)
MEMORY_OP(LDRH,  true,  2, false)
MEMORY_OP(LDRSB, true,  1, true)
MEMORY_OP(LDRSH, true,  2, true)

static void predicate_skip(DisasContext *s, unsigned condition)
{
    TCGv_i32 flag;
    TCGv_i32 z;
    TCGCond skip = (condition & 1) ? TCG_COND_NE : TCG_COND_EQ;

    switch (condition >> 1) {
    case 0: /* EQ, NE */
        flag = load_state(state(z));
        break;
    case 1: /* CS, CC */
        flag = load_state(state(c));
        break;
    case 2: /* MI, PL */
        flag = load_state(state(n));
        break;
    case 3: /* VS, VC */
        flag = load_state(state(v));
        break;
    case 4: /* HI, LS */
        z = load_state(state(z));
        tcg_gen_xori_i32(z, z, 1);
        flag = load_state(state(c));
        tcg_gen_and_i32(flag, flag, z);
        break;
    case 5: /* GE, LT */
    case 6: /* GT, LE */
        flag = load_state(state(n));
        tcg_gen_setcond_i32(TCG_COND_EQ, flag, flag, load_state(state(v)));
        if (condition >= 12) {
            z = load_state(state(z));
            tcg_gen_xori_i32(z, z, 1);
            tcg_gen_and_i32(flag, flag, z);
        }
        break;
    default: /* AL */
        return;
    }
    tcg_gen_brcondi_i32(skip, flag, 0, s->exit);
}

static const void *translate_word(uint32_t instruction)
{
    TranslationBlock *tb = ctrboot_tcg_begin_block();
    DisasContext s;
    unsigned condition = instruction >> 28;

    if (tb == NULL) {
        return NULL;
    }
    s.exit = gen_new_label();
    predicate_skip(&s, condition);
    if (condition == 15 || !decode_a32(&s, instruction)) {
        set_status(CTRBOOT_GUEST_UNSUPPORTED);
    }
    gen_set_label(s.exit);
    return ctrboot_tcg_end_block(tb) ? tb->tc.ptr : NULL;
}

/* Blocks depend on the instruction word alone, even with a PC-relative operand. */
struct GuestBlock {
    uint32_t word;
    const void *code;
};

static const void *find_block(struct GuestBlock *cache, unsigned count,
                              uint32_t word)
{
    unsigned slot = (word ^ (word >> 11) ^ (word >> 21)) % count;
    struct GuestBlock *block = &cache[slot];

    if (block->code == NULL || block->word != word) {
        const void *code = translate_word(word);
        if (code == NULL) {
            ctrboot_tcg_reset_blocks();
            memset(cache, 0, count * sizeof(*cache));
            code = translate_word(word);
        }
        block->word = word;
        block->code = code;
    }

    return block->code;
}

enum ctrboot_guest_status ctrboot_guest_run(void *ram, uint32_t ram_size,
    uint32_t ram_base, uint32_t entry, uint32_t instruction_budget,
    struct ctrboot_guest_result *result)
{
    struct GuestState guest = {
        .regs = { [PC] = entry },
        .status = RUNNING,
        .ram = ram,
        .base = ram_base,
        .size = ram_size,
    };
    struct GuestBlock cache[64] = { 0 };
    uint32_t word = 0;
    uint32_t instructions = 0;

    ctrboot_tcg_reset_blocks();
    while (instructions < instruction_budget && guest.status == RUNNING) {
        uint32_t pc = guest.regs[PC];
        uint32_t offset = pc - ram_base;
        const void *code;

        word = 0;
        if (ram == NULL || ram_size < 4 ||
            ram_size - 1 > UINT32_MAX - ram_base ||
            (pc & 3) != 0 || offset > ram_size - 4) {
            guest.fault_address = pc;
            guest.status = CTRBOOT_GUEST_MEMORY_FAULT;
            break;
        }
        word = (uint32_t)guest.ram[offset] |
               (uint32_t)guest.ram[offset + 1] << 8 |
               (uint32_t)guest.ram[offset + 2] << 16 |
               (uint32_t)guest.ram[offset + 3] << 24;
        code = find_block(cache, ARRAY_SIZE(cache), word);
        if (code == NULL) {
            guest.status = CTRBOOT_GUEST_TRANSLATION_FAILED;
            break;
        }

        guest.next_pc = pc + 4;
        instructions++;
        if (tcg_qemu_tb_exec((CPUArchState *)&guest, code) != 0) {
            guest.status = CTRBOOT_GUEST_TRANSLATION_FAILED;
        }
        if (guest.status == RUNNING || guest.status == CTRBOOT_GUEST_HALTED) {
            guest.regs[PC] = guest.next_pc;
        }
    }

    if (guest.status == RUNNING) {
        guest.status = CTRBOOT_GUEST_BUDGET_EXHAUSTED;
    }
    memcpy(result->regs, guest.regs, sizeof(result->regs));
    result->cpsr = guest.n << 31 | guest.z << 30 | guest.c << 29 | guest.v << 28;
    result->instructions = instructions;
    result->instruction = word;
    result->fault_address = guest.fault_address;
    return guest.status;
}
