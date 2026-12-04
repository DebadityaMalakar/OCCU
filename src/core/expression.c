#include "occu/occu.h"

typedef struct {
    const char *next;
    OccArena *arena;
    OccProgram *program;
    OccError error;
    bool optimize;
} Parser;

static void space(Parser *p)
{
    while (occr_space((unsigned char)*p->next)) ++p->next;
}

static bool unary(OccOp op)
{
    return op == OCC_NEG || op == OCC_FACT;
}

static bool fused(OccOp op)
{
    return op >= OCC_ADDI && op <= OCC_MULI;
}

static uint16_t node(Parser *p, OccOp op, uint16_t a, uint16_t b, OccInt value)
{
    OccNode *nodes = p->program->nodes;
    if (p->error) return 0;
    if (p->optimize && op != OCC_CONST && nodes[a].op == OCC_CONST &&
        (unary(op) || nodes[b].op == OCC_CONST) &&
        occu_native(op, nodes[a].literal, nodes[b].literal, &value) == OCC_OK)
        op = OCC_CONST;
    if (p->optimize && op != OCC_CONST && !unary(op)) {
        OccNode right = nodes[b];
        if (right.op == OCC_CONST && !right.literal.count && !right.literal.negative) {
            if (!right.literal.small && (op == OCC_ADD || op == OCC_SUB)) return a;
            if (right.literal.small == 1 && (op == OCC_MUL || op == OCC_DIV || op == OCC_POW)) return a;
        }
    }
    if (p->optimize) {
        for (uint16_t i = 0; i < p->program->count; ++i) {
            if (nodes[i].op != op) continue;
            if (op == OCC_CONST) {
                if (occu_equal(nodes[i].literal, value)) return i;
            } else if (nodes[i].left == a && nodes[i].right == b) return i;
        }
    }
    if (p->program->count == OCC_MAX_NODES) { p->error = OCC_LIMIT; return 0; }
    uint16_t index = p->program->count++;
    nodes[index] = (OccNode){value, a, b, (uint8_t)op};
    return index;
}

static uint16_t expression(Parser *, unsigned, unsigned);

static uint16_t literal(Parser *p)
{
    unsigned base = 10;
    if (*p->next == '0') {
        switch (p->next[1]) {
        case 'x': case 'X': base = 16; break;
        case 'b': case 'B': base = 2; break;
        case 'o': case 'O': base = 8; break;
        default: break;
        }
        if (base != 10) p->next += 2;
    }
    const char *start = p->next;
    int d;
    while ((d = occr_digit((unsigned char)*p->next)) >= 0 && (unsigned)d < base)
        ++p->next;
    OccInt value = {0};
    p->error = occu_literal(p->arena, start, (size_t)(p->next - start), base, &value);
    return node(p, OCC_CONST, 0, 0, value);
}

static uint16_t expression(Parser *p, unsigned minimum, unsigned depth)
{
    if (depth == OCC_MAX_DEPTH) { p->error = OCC_LIMIT; return 0; }
    space(p);
    char first = *p->next;
    uint16_t left;
    if (first == '(') {
        ++p->next;
        left = expression(p, 0, depth + 1);
        if (p->error) return 0;
        if (*p->next != ')') { p->error = OCC_SYNTAX; return 0; }
        ++p->next;
    } else if (first == '-' || first == '+') {
        ++p->next;
        left = expression(p, 30, depth + 1);
        if (first == '-') left = node(p, OCC_NEG, left, left, occu_u64(0));
    } else left = literal(p);

    while (!p->error) {
        space(p);
        OccOp op;
        unsigned precedence;
        if (*p->next == '!') {
            ++p->next;
            left = node(p, OCC_FACT, left, left, occu_u64(0));
            continue;
        }
        switch (*p->next) {
        case '+': op = OCC_ADD; precedence = 10; break;
        case '-': op = OCC_SUB; precedence = 10; break;
        case '*': op = OCC_MUL; precedence = 20; break;
        case '/': op = OCC_DIV; precedence = 20; break;
        case '%': op = OCC_MOD; precedence = 20; break;
        case '^': op = OCC_POW; precedence = 40; break;
        default: return left;
        }
        if (precedence < minimum) break;
        ++p->next;
        uint16_t right = expression(p, precedence + (op != OCC_POW), depth + 1);
        left = node(p, op, left, right, occu_u64(0));
    }
    return left;
}

static bool immediate(const OccProgram *p, OccNode n)
{
    return n.op >= OCC_ADD && n.op <= OCC_MUL && p->nodes[n.right].op == OCC_CONST;
}

static bool encode(OccArena *arena, OccProgram *p)
{
    size_t mark = arena->used;
    uint16_t *uses = occr_alloc(arena, (size_t)p->count * 3 * sizeof *uses, _Alignof(uint16_t));
    if (!uses) return false;
    occr_fill(uses, 0, p->count * sizeof *uses);
    uint16_t *registers = uses + p->count, *free_regs = registers + p->count;
    uint16_t available = 0;
    uses[p->root] = 1;
    for (uint16_t i = p->count; i-- > 0;) {
        OccNode n = p->nodes[i];
        if (!uses[i] || n.op == OCC_CONST) continue;
        ++uses[n.left];
        if (!unary((OccOp)n.op) && !immediate(p, n)) ++uses[n.right];
    }
    for (uint16_t i = 0; i < p->count; ++i) {
        OccNode n = p->nodes[i];
        if (!uses[i]) continue;
        uint16_t left = i, right = 0;
        if (n.op != OCC_CONST) {
            left = registers[n.left];
            if (!--uses[n.left]) free_regs[available++] = left;
            if (immediate(p, n)) {
                right = n.right;
                n.op = (uint8_t)(n.op - OCC_ADD + OCC_ADDI);
            } else if (!unary((OccOp)n.op)) {
                right = registers[n.right];
                if (!--uses[n.right]) free_regs[available++] = right;
            }
        }
        uint16_t dst = available ? free_regs[--available] : p->registers++;
        registers[i] = dst;
        p->code[p->length++] = (OccInstruction){dst, left, right, n.op};
    }
    p->code[p->length++] = (OccInstruction){0, registers[p->root], 0, OCC_RETURN};
    arena->used = mark;
    return true;
}

OccError occu_compile(OccArena *arena, const char *source, bool optimize, OccProgram *out)
{
    if (!out) return OCC_ARGUMENT;
    *out = (OccProgram){0};
    if (!arena || !source) return OCC_ARGUMENT;
    size_t mark = arena->used;
    size_t capacity = 0;
    while (capacity <= OCC_MAX_SOURCE && source[capacity]) ++capacity;
    if (capacity > OCC_MAX_SOURCE) return OCC_LIMIT;
    if (capacity > OCC_MAX_NODES) capacity = OCC_MAX_NODES;
    out->nodes = occr_alloc(arena, capacity * sizeof *out->nodes, _Alignof(OccNode));
    if (!out->nodes) return OCC_MEMORY;
    Parser parser = {source, arena, out, OCC_OK, optimize};
    out->root = expression(&parser, 0, 0);
    if (!parser.error && *parser.next) parser.error = OCC_SYNTAX;
    if (!parser.error) {
        out->code = occr_alloc(arena, (out->count + 1u) * sizeof *out->code,
                               _Alignof(OccInstruction));
        if (out->code && encode(arena, out)) return OCC_OK;
        parser.error = OCC_MEMORY;
    }
    arena->used = mark;
    *out = (OccProgram){0};
    return parser.error;
}

static bool arithmetic_op(OccOp op)
{
    return (op >= OCC_ADD && op <= OCC_POW) || unary(op);
}

static bool canonical(OccInt value)
{
    if (!value.count) return !value.limbs && (value.small || !value.negative);
    return value.count >= 3 && value.count <= SIZE_MAX / sizeof(uint32_t) &&
           !value.small && value.limbs && value.limbs[value.count - 1] != 0;
}

static bool constant(const OccProgram *p, uint16_t index)
{
    return index < p->count && p->nodes[index].op == OCC_CONST && canonical(p->nodes[index].literal);
}

static bool defined(const uint32_t *written, uint16_t count, uint16_t reg)
{
    return reg < count && (written[reg / 32] & (UINT32_C(1) << (reg % 32)));
}

OccError occu_verify(const OccProgram *p)
{
    if (!p || !p->code || !p->nodes || !p->count || p->count > OCC_MAX_NODES ||
        p->root >= p->count || p->length < 2 || p->length > OCC_MAX_NODES + 1 ||
        !p->registers || p->registers > OCC_MAX_NODES) return OCC_INVALID_PROGRAM;
    uint32_t written[OCC_MAX_NODES / 32] = {0};
    for (uint16_t i = 0; i < p->length; ++i) {
        OccInstruction ins = p->code[i];
        OccOp op = (OccOp)ins.op;
        if (op == OCC_RETURN) {
            return i + 1 == p->length && defined(written, p->registers, ins.left)
                       ? OCC_OK : OCC_INVALID_PROGRAM;
        }
        if (ins.dst >= p->registers) return OCC_INVALID_PROGRAM;
        if (op == OCC_CONST) {
            if (!constant(p, ins.left)) return OCC_INVALID_PROGRAM;
        } else {
            if ((!arithmetic_op(op) && !fused(op)) || !defined(written, p->registers, ins.left))
                return OCC_INVALID_PROGRAM;
            if (fused(op) ? !constant(p, ins.right) :
                (!unary(op) && !defined(written, p->registers, ins.right))) return OCC_INVALID_PROGRAM;
        }
        written[ins.dst / 32] |= UINT32_C(1) << (ins.dst % 32);
    }
    return OCC_INVALID_PROGRAM;
}

OccError occu_run_trace(OccArena *arena, const OccProgram *p, OccArithmetic arithmetic,
                        void *context, OccTrace trace, void *trace_context, OccInt *out)
{
    if (!arena || !out) return OCC_ARGUMENT;
    OccError checked = occu_verify(p);
    if (checked) return checked;
    size_t mark = arena->used;
    OccInt local[16];
    OccInt *registers = local;
    if (p->registers > sizeof local / sizeof *local) {
        registers = occr_alloc(arena, p->registers * sizeof *registers, _Alignof(OccInt));
        if (!registers) return OCC_MEMORY;
    }
    OccInt forwarded = occu_u64(0);
    uint16_t last = UINT16_MAX;
    for (uint16_t i = 0; i < p->length; ++i) {
        OccInstruction ins = p->code[i];
        OccInt result;
        if (ins.op == OCC_CONST) result = p->nodes[ins.left].literal;
        else {
            OccInt left = ins.left == last ? forwarded : registers[ins.left];
            if (ins.op == OCC_RETURN) { *out = left; if (!left.count && !trace) arena->used = mark; return OCC_OK; }
            OccInt right = occu_u64(0);
            OccOp op = (OccOp)ins.op;
            if (fused(op)) {
                right = p->nodes[ins.right].literal;
                op = (OccOp)(op - OCC_ADDI + OCC_ADD);
            } else if (!unary(op)) {
                right = ins.right == last ? forwarded : registers[ins.right];
            }
            OccError error = arithmetic ? arithmetic(context, op, left, right, &result)
                                        : occu_big(arena, op, left, right, &result);
            if (error) { arena->used = mark; return error; }
        }
        if (last != UINT16_MAX && last != ins.dst) registers[last] = forwarded;
        last = ins.dst;
        forwarded = result;
        if (trace) trace(trace_context, i, ins.dst, result);
    }
    arena->used = mark;
    return OCC_SYNTAX;
}

OccError occu_run(OccArena *arena, const OccProgram *p, OccArithmetic arithmetic,
                  void *context, OccInt *out)
{
    return occu_run_trace(arena, p, arithmetic, context, NULL, NULL, out);
}

OccError occu_direct(OccArena *arena, const OccProgram *program, OccInt *out)
{
    if (!arena || !out) return OCC_ARGUMENT;
    if (!program || !program->nodes || !program->count || program->count > OCC_MAX_NODES ||
        program->root >= program->count) return OCC_INVALID_PROGRAM;
    for (uint16_t i = 0; i < program->count; ++i) {
        OccNode n = program->nodes[i];
        if (n.op == OCC_CONST ? !canonical(n.literal) :
            (!arithmetic_op((OccOp)n.op) || n.left >= i || (!unary((OccOp)n.op) && n.right >= i)))
            return OCC_INVALID_PROGRAM;
    }
    size_t mark = arena->used;
    OccInt local[32];
    OccInt *values = local;
    if (program->count > sizeof local / sizeof *local) {
        values = occr_alloc(arena, program->count * sizeof *values, _Alignof(OccInt));
        if (!values) return OCC_MEMORY;
    }
    /* The direct evaluator takes an unoptimized, postorder IR. */
    for (uint16_t i = 0; i < program->count; ++i) {
        OccNode n = program->nodes[i];
        if (n.op == OCC_CONST) values[i] = n.literal;
        else {
            OccInt b = unary((OccOp)n.op) ? occu_u64(0) : values[n.right];
            OccError error = occu_big(arena, (OccOp)n.op, values[n.left], b, &values[i]);
            if (error) { arena->used = mark; return error; }
        }
    }
    *out = values[program->root];
    if (!out->count) arena->used = mark;
    return OCC_OK;
}

void occu_dump(OccWriter *w, const OccProgram *p, bool bytecode)
{
    static const char *const names[] = {
        "CONST", "ADD", "SUB", "MUL", "DIV", "MOD", "POW", "NEG", "RETURN", "ADD_IMM", "SUB_IMM", "MUL_IMM", "FACT"
    };
    uint16_t count = bytecode ? p->length : p->count;
    for (uint16_t i = 0; i < count; ++i) {
        OccInstruction ins;
        if (bytecode) ins = p->code[i];
        else {
            OccNode n = p->nodes[i];
            ins = (OccInstruction){i, n.op == OCC_CONST ? i : n.left, n.right, n.op};
        }
        occr_u64(w, i);
        occr_put(w, ' ');
        occr_write(w, names[ins.op]);
        if (ins.op != OCC_RETURN) {
            occr_put(w, ' ');
            occr_u64(w, ins.dst);
        }
        occr_put(w, ' ');
        if (ins.op == OCC_CONST) {
            OccInt value = p->nodes[ins.left].literal;
            if (value.count) {
                static const char hex[] = "0123456789abcdef";
                if (value.negative) occr_put(w, '-');
                occr_write(w, "0x");
                for (size_t limb = value.count; limb-- > 0;)
                    for (unsigned shift = 32; shift; shift -= 4)
                        occr_put(w, hex[(value.limbs[limb] >> (shift - 4)) & 15]);
                occr_put(w, '\n');
                continue;
            }
            if (value.negative) occr_put(w, '-');
            occr_u64(w, value.small);
        } else {
            occr_u64(w, ins.left);
            if (!unary((OccOp)ins.op) && ins.op != OCC_RETURN) {
                occr_put(w, ' ');
                if (fused((OccOp)ins.op)) occr_put(w, '#');
                occr_u64(w, ins.right);
            }
        }
        occr_put(w, '\n');
    }
}
