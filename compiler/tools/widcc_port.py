"""Miser 16 CPU changes to widcc. Line numbers refer to the verified upstream sources.

Each line keeps its original 1-based index. For an insertion, append to the previous
line. For a replacement, leave empty slots for the other lines in the old range.
"""


def replace(lines, first, last, code=''):
    lines[first:last + 1] = [code] + [''] * (last - first)


def header(s):
    s[1] = '#ifndef __cplusplus\n' + s[1] + '#endif\n'
    s[5] = s[17] = ''
    s[154] += 'char *builtin_file(char *path);  // main.cpp: headers compiled into the binary\n'
    s[204] += '  bool is_noinline;\n'
    s[287] += '  bool is_index; // Miser 16 CPU: cast of a 32-bit array index\n'
    s[357] += 'void reset_parser(void);\nvoid reset_macros(void);\n'
    s[389] += '  bool is_volatile;   // Miser 16 CPU: kept so that I/O accesses are never dropped or merged\n'
    s[464] = s[464].replace('init_ty_lp64', 'init_ty_miser16')
    s[512] = s[512].replace('file_exists', 'miser16_file_exists')
    s[532] += """extern bool opt_char8;         // Miser 16 CPU: char holds 8 bits (still one per word)
extern bool opt_byte_sizeof;   // Miser 16 CPU: sizeof counts like a byte machine
"""


def types(s):
    # Word sizes and alignment for scalar types and pointers.
    for n in (9, 10, 11, 12, 15, 16, 17, 18, 20, 21, 22, 159, 187):
        size = 2 if n in (11, 12, 17, 18, 20, 21, 22) else 1
        for old in (2, 4, 8, 16):
            s[n] = s[n].replace(f', {old}, {old}', f', {size}, 1')
    replace(s, 28, 44, """// Miser 16 CPU: the unit of sizeof is one 16-bit word.
void init_ty_miser16(void) {
  define_macro("__CHAR_BIT__", opt_char8 ? "8" : "16");
  if (opt_char8)
    define_macro("__CHAR8__", "1");
  define_macro("__SIZEOF_SHORT__", "1");
  define_macro("__SIZEOF_INT__", "1");
  define_macro("__SIZEOF_LONG__", "2");
  define_macro("__SIZEOF_POINTER__", "1");
  define_macro("__SIZEOF_SIZE_T__", "1");
  define_macro("__SIZEOF_PTRDIFF_T__", "1");
  define_macro("__SIZE_TYPE__", "unsigned int");
  define_macro("__PTRDIFF_TYPE__", "int");
  ty_size_t = ty_uint;
  ty_intptr_t = ty_ptrdiff_t = ty_int;
""")
    s[195] += '    case TY_PCHAR:\n'
    s[225] = s[225].replace('* 8', '* 16')
    s[243] = s[243].replace('is_unsigned', 'is_unsigned && ty->kind != TY_BOOL && !(opt_char8 && ty->kind == TY_CHAR)')
    s[346] = s[346].replace('ty_ullong', 'ty_uint')


def preprocess(s):
    for n in (817, 830, 835, 849):
        s[n] = s[n].replace('file_exists', 'miser16_file_exists')
    s[1333] = s[1333].replace('"1"', '"0"')
    replace(s, 1349, 1351, '  define_macro("__MISER16CPU__", "1");\n')
    replace(s, 1357, 1360)
    s[1455] = s[1455].replace('))', ') || equal(tok, "noinline") || equal(tok, "__noinline__"))')
    s[1515] += """// Forget every macro, so that the next file starts clean.
void reset_macros(void) {
  macros = (HashMap){0};
  pragma_once = (HashMap){0};
  include_guards = (HashMap){0};
}

"""


def tokenize(s):
    s[210] = s[210].replace('"__asm"', '"asm", "__asm"')
    replace(s, 216, 217)
    s[432] = """  // Infer a type (int is 16 bits, long is 32 bits).
  if (ll)
    error_tok(tok, "long long is not supported (the widest integer is 32 bits)");
  if ((uint64_t)val >> 32)
    error_tok(tok, "integer constant does not fit in 32 bits");

"""
    integer_type = """    if (u)
      ty = (l || val >> 16) ? ty_ulong : ty_uint;
    else if (l || val >> 15)
      ty = (val >> 31) ? ty_ulong : ty_long;
"""
    replace(s, 435, 444, integer_type)
    s[446] = '      ty = ty_int;\n'
    replace(s, 448, 463, integer_type.replace('>> 15', '>> 16'))
    s[465] = '      ty = (val >> 15) ? ty_uint : ty_int;\n'
    replace(s, 486, 506, '  error_tok(tok, "invalid integer constant (floating point is not supported)");\n')
    for n in (617, 624, 631):
        s[n] = '      error_at(p, "wide string literals are not supported; every char is already 16 bits");\n'
    s[639] = '      cur->val &= 0xffff;\n'
    s[813] = """  char *p = builtin_file(path);
  if (p)
    p = strdup(p);
  else
    p = read_file(path);
"""


def parse(s):
    s[145] += """static Node *to_assign(Node *binary);
static int64_t norm_val(int64_t v, Type *ty);
static char *widen(char *s, int n);
static int byte_size(Type *ty);
"""
    for n in (215, 222, 941, 3233):
        s[n] = s[n].replace('long', 'int')

    # volatile is significant for memory-mapped I/O.
    s[421] += '  bool vol = false;\n'
    s[450] = """    if (consume(&tok, tok, "volatile")) {
      vol = true;
      continue;
    }
    if (consume(&tok, tok, "const") ||
"""
    s[549] = s[557] = '      error_tok(tok, "long long is not supported (the widest integer is 32 bits)");\n'
    for n in (560, 563, 566):
        replace(s, n, n + 1, '      error_tok(tok, "floating point is not supported");\n')
    s[574] += """  if (vol && !ty->is_volatile) {
    ty = copy_type(ty);
    ty->is_volatile = true;
  }
"""
    s[743] = s[743].rstrip() + """ {
      if (equal(tok, "volatile"))
        ty->is_volatile = true;
"""
    s[744] += '    }\n'
    for n in (862, 869, 870):
        s[n] = s[n].replace('INT32', 'INT16')
    for n in (884, 885):
        s[n] = s[n].replace('< 8', '< 2')

    # Initializers, stack words and constant expressions.
    s[1045] = s[1045].replace('str[i]', '(unsigned char)str[i]')
    s[1496] += """
// Miser 16 CPU: init_data holds two bytes (one target word, host order) per unit of size.
static char *widen(char *s, int n) {
  uint16_t *w = calloc(n + 1, 2);
  for (int i = 0; i < n; i++)
    w[i] = (unsigned char)s[i];
  return (char *)w;
}
"""
    s[1498] += '  uint16_t *w = (uint16_t *)buf;\n'
    s[1500] = '    return w[0];\n'
    replace(s, 1502, 1506, '    return w[0] | (uint32_t)w[1] << 16;\n')
    replace(s, 1511, 1519, """  uint16_t *w = (uint16_t *)buf;
  w[0] = val;
  if (sz == 2)
    w[1] = val >> 16;
  else if (sz != 1)
""")
    s[1540] = s[1540].replace('offset + mem->offset', '2 * (offset + mem->offset)')
    s[1581] = s[1581].replace('+ offset', '+ 2 * offset')
    s[1601] = s[1601].replace('1, var->ty->size', '2, var->ty->size + 1')
    replace(s, 1772, 1777, """    begin = norm_val(begin, cond_ty);
    end = norm_val(end, cond_ty);
""")
    s[2031] += """

// Miser 16 CPU: bring a constant into the range of its type, so that constant
// expressions wrap at 16 or 32 bits exactly like the generated code.
static int64_t norm_val(int64_t v, Type *ty) {
  if (!ty || !(is_integer(ty) || ty->base || ty->kind == TY_ENUM))
    return v;
  if (ty->kind == TY_BOOL)
    return v & 1;
  if (opt_char8 && (ty->kind == TY_CHAR || ty->kind == TY_PCHAR))
    return ty->is_unsigned ? (int64_t)(uint8_t)v : (int64_t)(int8_t)v;
  if (ty->size == 1)
    return ty->is_unsigned ? (int64_t)(uint16_t)v : (int64_t)(int16_t)v;
  if (ty->size == 2 && !ty->base)
    return ty->is_unsigned ? (int64_t)(uint32_t)v : (int64_t)(int32_t)v;
  return v;
}
"""
    s[2032] += 'static int64_t eval3(Node *node, char ***label);\n\n'
    s[2036] += """static int64_t eval2(Node *node, char ***label) {
  char **before = label ? *label : NULL;
  int64_t v = eval3(node, label);
  if (label && *label != before)
    return v;
  return norm_val(v, node->ty);
}

"""
    s[2043] = s[2043].replace('eval2', 'eval3')
    replace(s, 2065, 2069)
    replace(s, 2089, 2094, '    return (uint64_t)eval(node->lhs) << (eval(node->rhs) & 31);\n')
    replace(s, 2096, 2098, '    return (uint64_t)eval(node->lhs) >> (eval(node->rhs) & 31);\n')
    replace(s, 2100, 2102, '    return eval(node->lhs) >> (eval(node->rhs) & 31);\n')
    replace(s, 2144, 2148)
    replace(s, 2168, 2176, '    return eval2(node->lhs, label);\n')

    # sizeof, simple assignments and address arithmetic.
    s[2280] += """// With --byte-sizeof, report sizes in 8-bit bytes.
static int byte_size(Type *ty) {
  if (ty->kind == TY_CHAR || ty->kind == TY_PCHAR || ty->kind == TY_BOOL || ty->kind == TY_VOID || ty->kind == TY_FUNC)
    return 1;
  if (ty->kind == TY_ARRAY)
    return ty->array_len * byte_size(ty->base);
  if (ty->kind == TY_STRUCT || ty->kind == TY_UNION) {
    int n = 0, wide = 0;
    for (Member *m = ty->members; m; m = m->next) {
      int s = byte_size(m->ty);
      if (s > 1)
        wide = 1, n = align_to(n, 2);
      n = ty->kind == TY_UNION ? MAX(n, s) : n + s;
    }
    return wide ? align_to(n, 2) : n;
  }
  return ty->size * 2;
}

static bool is_simple_lval(Node *n) {
  while (n->kind == ND_MEMBER)
    n = n->lhs;
  return n->kind == ND_VAR;
}

"""
    s[2285] += """  // Miser 16 CPU: a variable or a member of one can be named twice.
  if (is_simple_lval(binary->lhs))
    return new_binary(ND_ASSIGN, binary->lhs,
                      new_binary(binary->kind, binary->lhs, binary->rhs, tok), tok);

"""
    s[2548] += """// Miser 16 CPU: addresses have 16 bits, so only the low word of a 32-bit index counts.
// is_index tells the optimizer that the high word is zero in every valid program.
static Node *short_index(Node *n) {
  if (!is_integer(n->ty) || n->ty->size != 2)
    return n;
  bool u = n->ty->is_unsigned;
  n = new_cast(n, ty_uint);
  n->is_index = u;
  return n;
}

"""
    s[2573] += '  rhs = short_index(rhs);\n'
    s[2594] += '    rhs = short_index(rhs); rhs->is_index = false;\n'
    s[2602] = s[2602].replace('ty_llong', 'ty_int')
    for n in range(2865, 2911):
        s[n] = s[n].replace(' 8', ' 16')
    s[2981] = '  if (is_simple_lval(node)) {\n    ref = node;\n  } else' + s[2981][1:]
    s[3190] += '\n    if (opt_byte_sizeof)\n      return new_ulong(byte_size(ty), start);\n'
    s[3358] = s[3358].replace('= name;', '= widen(name, strlen(name) + 1);')
    s[3365] = s[3365].replace('tok, ', 'tok, equal(tok, "asm") || equal(tok, "__asm__") ? "asm is supported only as the whole body of a function" : ')
    s[3376] = s[3376].replace('tok->str;', 'widen(tok->str, tok->ty->array_len);')

    # Function attributes and per-translation-unit state.
    s[3469] += 'static Token *decl_start;   // first token of the current global declaration\n'
    s[3480] += """  for (Token *t = decl_start; t && t->kind != TK_EOF; t = t->next) {      // __attribute__((noinline)) before or after the name
    for (Token *a = t->attr_next; a; a = a->attr_next)
      if (equal(a, "noinline") || equal(a, "__noinline__")) fn->is_noinline = true;
    if (equal(t, "{") || equal(t, ";")) break;
  }
"""
    s[3570] += 'void reset_parser(void) {\n  scope = calloc(1, sizeof(Scope));\n}\n\n'
    s[3580] += '    decl_start = tok;\n'


def adapt(name, data):
    changes = {'widcc.h': header, 'type.c': types, 'preprocess.c': preprocess,
               'tokenize.c': tokenize, 'parse.c': parse}
    if name not in changes:
        return data
    lines = [''] + data.decode('utf-8').splitlines(keepends=True)
    changes[name](lines)
    return ''.join(lines).encode('utf-8')
