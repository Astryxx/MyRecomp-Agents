"""Small Lua 5.1 compiler for debug chunks: the retail game has Lua's text parser stripped
("parser not loaded") but loads bytecode, so the live control port takes compiled chunks
("luab <hex>", runtime/kernel/debug_lua.cpp). Output format matches the game's own chunks:
Lua 5.1, big-endian, int/size_t/Instruction 4 bytes, lua_Number a 4-byte float.

Supported (plain Lua 5.1 syntax; statements may be separated by newlines or ';'):
    statements:  calls, assignments (a, b.c, d[e] = x, y), local a, b = ..., do ... end,
                 if/elseif/else, while, numeric for, generic for (for k, v in pairs(t)),
                 break, return, function a.b:c(...) ... end, local function f(...) ... end
    expressions: nil/true/false, numbers, strings ("", ''), names, field and index access,
                 calls and method calls, function(...) ... end (with upvalues),
                 table constructors {1, 2, k = v, [e] = v}, and every operator:
                 or and < <= > >= == ~= .. + - * / % ^ not # unary -
    comments:    -- to the end of the line
Not supported: varargs (...), long strings and comments ([[...]]), repeat/until, multiple
results passed on from a call inside an argument list or table constructor (only the first
result is used there; `a, b = f()`, `local a, b = f()`, `for ... in f()` take them all).

    python -I tools/luamini.py "<code>"      prints the chunk as hex
    python -I tools/luamini.py -f file.lua   compiles a file
"""
import re
import struct
import sys

OPS = ('MOVE LOADK LOADBOOL LOADNIL GETUPVAL GETGLOBAL GETTABLE SETGLOBAL SETUPVAL SETTABLE '
       'NEWTABLE SELF ADD SUB MUL DIV MOD POW UNM NOT LEN CONCAT JMP EQ LT LE TEST TESTSET CALL '
       'TAILCALL RETURN FORLOOP FORPREP TFORLOOP SETLIST CLOSE CLOSURE VARARG').split()
OP = {name: i for i, name in enumerate(OPS)}
BITRK = 256
MAXRK = 255
SBX_BIAS = 131071
FIELDS_PER_FLUSH = 50

KEYWORDS = {'and', 'break', 'do', 'else', 'elseif', 'end', 'false', 'for', 'function', 'if', 'in',
            'local', 'nil', 'not', 'or', 'repeat', 'return', 'then', 'true', 'until', 'while'}
# binary operators: (left priority, right priority), as in lparser.c
BINARY = {'or': (1, 1), 'and': (2, 2),
          '<': (3, 3), '<=': (3, 3), '>': (3, 3), '>=': (3, 3), '==': (3, 3), '~=': (3, 3),
          '..': (5, 4), '+': (6, 6), '-': (6, 6), '*': (7, 7), '/': (7, 7), '%': (7, 7),
          '^': (10, 9)}
UNARY_PRIORITY = 8
ARITH = {'+': 'ADD', '-': 'SUB', '*': 'MUL', '/': 'DIV', '%': 'MOD', '^': 'POW'}
BLOCK_END = {'end', 'else', 'elseif', 'until', None}

TOKEN = re.compile(r'(?P<num>0[xX][0-9a-fA-F]+|\d+(?:\.\d*)?(?:[eE][-+]?\d+)?|\.\d+(?:[eE][-+]?\d+)?)'
                   r'|(?P<str>"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\')'
                   r'|(?P<name>[A-Za-z_][A-Za-z0-9_]*)'
                   r'|(?P<op>\.\.\.|\.\.|==|~=|<=|>=|[-+*/%^#<>=(){}\[\];:,.])')


def unescape(body):
    out, i = [], 0
    simple = {'n': '\n', 't': '\t', 'r': '\r', 'a': '\a', 'b': '\b', 'f': '\f', 'v': '\v',
              '\\': '\\', '"': '"', "'": "'", '\n': '\n'}
    while i < len(body):
        ch = body[i]
        if ch != '\\':
            out.append(ch)
            i += 1
            continue
        nxt = body[i + 1]
        if nxt in simple:
            out.append(simple[nxt])
            i += 2
        elif nxt.isdigit():
            m = re.match(r'\d{1,3}', body[i + 1:])
            out.append(chr(int(m.group())))
            i += 1 + len(m.group())
        else:
            raise SyntaxError(f'bad escape \\{nxt}')
    return ''.join(out)


def tokenize(src):
    """-> list of (kind, value, line); kinds: num str name kw op eof"""
    out, pos, line = [], 0, 1
    src = src.replace('\r', '')
    while pos < len(src):
        ch = src[pos]
        if ch == '\n':
            line += 1
            pos += 1
            continue
        if ch in ' \t':
            pos += 1
            continue
        if src.startswith('--', pos):
            if src.startswith('--[[', pos) or src.startswith('--[=', pos):
                raise SyntaxError(f'line {line}: long comments are not supported')
            end = src.find('\n', pos)
            pos = len(src) if end < 0 else end
            continue
        if src.startswith('[[', pos) or src.startswith('[=', pos):
            raise SyntaxError(f'line {line}: long strings are not supported')
        m = TOKEN.match(src, pos)
        if not m:
            raise SyntaxError(f'line {line}: bad character {src[pos:pos + 10]!r}')
        pos = m.end()
        kind = m.lastgroup
        val = m.group(kind)
        if kind == 'num':
            val = float(int(val, 16)) if val[:2].lower() == '0x' else float(val)
        elif kind == 'str':
            val = unescape(val[1:-1])
        elif kind == 'name' and val in KEYWORDS:
            kind = 'kw'
        out.append((kind, val, line))
    out.append(('eof', None, line))
    return out


class BlockScope:
    def __init__(self, nactive, is_loop):
        self.nactive = nactive      # number of active locals when the block started
        self.is_loop = is_loop
        self.breaks = []            # JMP instructions to patch to the loop's exit
        self.captured = False       # a local of this block is an upvalue of a closure


class FuncState:
    """One function being compiled. Locals live in registers 0..len(actives)-1; temporaries
    above them, from self.top up. Every expression is compiled into a fresh register."""

    def __init__(self, parent, params):
        self.parent = parent
        self.code, self.k, self.protos = [], [], []
        self.actives = []                  # [(name, reg)] innermost last
        self.upvals = []                   # [(name, 'local'|'upval', index in parent)]
        self.blocks = []
        self.nparams = len(params)
        self.top = 0
        self.maxstack = 2
        for p in params:
            self.add_local(p, self.reg())

    # ------------------------------------------------------------ code
    def const(self, v):
        key = (type(v).__name__, v)
        for i, c in enumerate(self.k):
            if (type(c).__name__, c) == key:
                return i
        self.k.append(v)
        return len(self.k) - 1

    def emit(self, op, a, b=0, c=0):
        self.code.append(OP[op] | (a << 6) | (c << 14) | (b << 23))
        return len(self.code) - 1

    def emit_bx(self, op, a, bx):
        self.code.append(OP[op] | (a << 6) | (bx << 14))
        return len(self.code) - 1

    def emit_sbx(self, op, a, sbx):
        return self.emit_bx(op, a, sbx + SBX_BIAS)

    def jump(self):
        return self.emit_sbx('JMP', 0, 0)

    def patch(self, at, target=None):
        """points the jump/for instruction at `at` to `target` (default: the next instruction)"""
        target = len(self.code) if target is None else target
        ins = self.code[at]
        self.code[at] = (ins & 0x3FFF) | ((target - (at + 1) + SBX_BIAS) << 14)

    def reg(self):
        r = self.top
        self.top += 1
        if self.top > 250:
            raise SyntaxError('expression too complex (out of registers)')
        self.maxstack = max(self.maxstack, self.top)
        return r

    # ------------------------------------------------------------ names
    def add_local(self, name, reg):
        self.actives.append((name, reg))

    def find_local(self, name):
        for n, r in reversed(self.actives):
            if n == name:
                return r
        return None

    def locals_top(self):
        """first register above the active locals"""
        return self.actives[-1][1] + 1 if self.actives else 0

    def mark_captured(self, reg):
        """a closure captures the local in `reg`: its block must CLOSE it on exit"""
        pos = next(i for i in reversed(range(len(self.actives))) if self.actives[i][1] == reg)
        for b in reversed(self.blocks):
            if pos >= b.nactive:
                b.captured = True
                return

    def find_upval(self, name):
        for i, (n, _, _) in enumerate(self.upvals):
            if n == name:
                return i
        if self.parent is None:
            return None
        r = self.parent.find_local(name)
        if r is not None:
            self.parent.mark_captured(r)
            self.upvals.append((name, 'local', r))
            return len(self.upvals) - 1
        idx = self.parent.find_upval(name)
        if idx is None:
            return None
        self.upvals.append((name, 'upval', idx))
        return len(self.upvals) - 1

    def resolve(self, name):
        r = self.find_local(name)
        if r is not None:
            return ('local', r)
        u = self.find_upval(name)
        if u is not None:
            return ('upval', u)
        return ('global', name)


class Compiler:
    def __init__(self, src):
        self.t, self.i = tokenize(src), 0
        self.fs = FuncState(None, [])

    # ------------------------------------------------------------ tokens
    def peek(self, ahead=0):
        return self.t[self.i + ahead]

    def next(self):
        tok = self.t[self.i]
        self.i += 1
        return tok

    def check(self, kind, val=None):
        k, v, _ = self.peek()
        return k == kind and (val is None or v == val)

    def accept(self, kind, val):
        if self.check(kind, val):
            self.i += 1
            return True
        return False

    def error(self, msg):
        raise SyntaxError(f'line {self.peek()[2]}: {msg}')

    def expect(self, kind, val):
        if not self.accept(kind, val):
            k, v, _ = self.peek()
            self.error(f'expected {val!r}, got {v!r}')

    def name(self):
        k, v, _ = self.next()
        if k != 'name':
            self.i -= 1
            self.error(f'expected a name, got {v!r}')
        return v

    # ------------------------------------------------------------ chunk
    def compile(self):
        self.block()
        if not self.check('eof'):
            self.error(f'unexpected {self.peek()[1]!r}')
        self.fs.emit('RETURN', 0, 1)
        return self.fs

    def block_end(self):
        k, v, _ = self.peek()
        return k == 'eof' or (k == 'kw' and v in BLOCK_END)

    def block(self, is_loop=False, nactive=None):
        """statements up to a block end; `nactive` lets a loop's variables, declared just
        before its body, belong to the body's scope"""
        fs = self.fs
        scope = BlockScope(len(fs.actives) if nactive is None else nactive, is_loop)
        fs.blocks.append(scope)
        while not self.block_end():
            if self.accept('op', ';'):
                continue
            if self.check('kw', 'return') or self.check('kw', 'break'):
                self.last_statement()
                self.accept('op', ';')
                if not self.block_end():
                    self.error("'return' and 'break' must end a block")
                break
            self.statement()
            fs.top = fs.locals_top()
        fs.blocks.pop()
        return scope

    def close_block(self, scope):
        """drops the block's locals; closes them if a closure captured one"""
        fs = self.fs
        if scope.nactive < len(fs.actives):
            floor = fs.actives[scope.nactive][1]
            del fs.actives[scope.nactive:]
            if scope.captured:
                fs.emit('CLOSE', floor)
        fs.top = fs.locals_top()

    def enclosing_loop(self):
        for b in reversed(self.fs.blocks):
            if b.is_loop:
                return b
        return None

    # ------------------------------------------------------------ statements
    def last_statement(self):
        fs = self.fs
        if self.accept('kw', 'break'):
            loop = self.enclosing_loop()
            if loop is None:
                self.error("'break' outside a loop")
            if loop.nactive < len(fs.actives):
                fs.emit('CLOSE', fs.actives[loop.nactive][1])   # no-op unless captured
            loop.breaks.append(fs.jump())
            return
        self.expect('kw', 'return')
        if self.block_end() or self.check('op', ';'):
            fs.emit('RETURN', 0, 1)
            return
        first = fs.top
        n = self.exprlist()
        fs.emit('RETURN', first, n + 1)

    def statement(self):
        fs = self.fs
        k, v, _ = self.peek()
        if k == 'kw':
            if v == 'local':
                self.i += 1
                if self.accept('kw', 'function'):
                    name = self.name()
                    r = fs.reg()
                    fs.add_local(name, r)     # visible inside its own body (recursion)
                    self.function_body(r, is_method=False)
                    return
                self.local_statement()
                return
            if v == 'if':
                return self.if_statement()
            if v == 'while':
                return self.while_statement()
            if v == 'for':
                return self.for_statement()
            if v == 'do':
                self.i += 1
                scope = self.block()
                self.close_block(scope)
                self.expect('kw', 'end')
                return
            if v == 'function':
                return self.function_statement()
            self.error(f'unexpected {v!r}')
        self.expr_statement()

    def local_statement(self):
        fs = self.fs
        names = [self.name()]
        while self.accept('op', ','):
            names.append(self.name())
        first = fs.top
        if self.accept('op', '='):
            self.exprlist_adjust(len(names))
        else:
            fs.emit('LOADNIL', first, first + len(names) - 1)
            for _ in names:
                fs.reg()
        for i, n in enumerate(names):
            fs.add_local(n, first + i)
        fs.top = first + len(names)

    def exprlist(self):
        """compiles a comma-separated expression list into consecutive registers; returns the count"""
        n = 1
        self.expr()
        while self.accept('op', ','):
            self.expr()
            n += 1
        return n

    def exprlist_adjust(self, want):
        """an expression list adjusted to exactly `want` values in consecutive registers from
        fs.top; a call in last place supplies the missing values"""
        fs = self.fs
        first = fs.top
        n = 0
        while True:
            r = self.expr()
            n += 1
            if not self.accept('op', ','):
                break
        missing = want - n
        last = fs.code[-1] if fs.code else 0
        if missing > 0 and last & 0x3F == OP['CALL'] and ((last >> 6) & 0xFF) == r:
            fs.code[-1] = (last & ~(0x1FF << 14)) | ((missing + 2) << 14)
            for _ in range(missing):
                fs.reg()
        elif missing > 0:
            fs.emit('LOADNIL', fs.top, fs.top + missing - 1)
            for _ in range(missing):
                fs.reg()
        fs.top = first + want
        fs.maxstack = max(fs.maxstack, fs.top)

    def if_statement(self):
        fs = self.fs
        exits = []
        self.expect('kw', 'if')
        while True:
            r = self.expr()
            self.expect('kw', 'then')
            fs.emit('TEST', r, 0, 0)
            skip = fs.jump()
            fs.top = r
            scope = self.block()
            self.close_block(scope)
            if self.check('kw', 'elseif') or self.check('kw', 'else'):
                exits.append(fs.jump())
            fs.patch(skip)
            if self.accept('kw', 'elseif'):
                continue
            if self.accept('kw', 'else'):
                scope = self.block()
                self.close_block(scope)
            self.expect('kw', 'end')
            break
        for j in exits:
            fs.patch(j)

    def loop_body(self, nactive=None):
        """block of a loop; returns its scope (breaks patched by the caller)"""
        scope = self.block(is_loop=True, nactive=nactive)
        self.close_block(scope)
        return scope

    def while_statement(self):
        fs = self.fs
        self.expect('kw', 'while')
        start = len(fs.code)
        r = self.expr()
        self.expect('kw', 'do')
        fs.emit('TEST', r, 0, 0)
        exit_jump = fs.jump()
        fs.top = r
        scope = self.loop_body()
        self.expect('kw', 'end')
        back = fs.jump()
        fs.patch(back, start)
        fs.patch(exit_jump)
        for b in scope.breaks:
            fs.patch(b)

    def for_statement(self):
        fs = self.fs
        self.expect('kw', 'for')
        first = self.name()
        base = fs.top
        nactive = len(fs.actives)
        if self.accept('op', '='):
            self.expr()                       # base: index
            self.expect('op', ',')
            self.expr()                       # base+1: limit
            if self.accept('op', ','):
                self.expr()                   # base+2: step
            else:
                fs.emit_bx('LOADK', fs.reg(), fs.const(1.0))
            self.expect('kw', 'do')
            for n in ('(for index)', '(for limit)', '(for step)'):
                fs.add_local(n, base + len(fs.actives) - nactive)
            prep = fs.emit_sbx('FORPREP', base, 0)
            fs.add_local(first, fs.reg())     # base+3: the visible copy
            scope = self.loop_body(nactive + 3)
            self.expect('kw', 'end')
            fs.patch(prep)
            loop = fs.emit_sbx('FORLOOP', base, 0)
            fs.patch(loop, prep + 1)
        else:
            names = [first]
            while self.accept('op', ','):
                names.append(self.name())
            self.expect('kw', 'in')
            self.exprlist_adjust(3)           # generator, state, control
            self.expect('kw', 'do')
            for n in ('(for generator)', '(for state)', '(for control)'):
                fs.add_local(n, base + len(fs.actives) - nactive)
            prep = fs.jump()
            for n in names:
                fs.add_local(n, fs.reg())
            fs.maxstack = max(fs.maxstack, base + 3 + max(len(names), 3))   # TFORLOOP's call
            scope = self.loop_body(nactive + 3)
            self.expect('kw', 'end')
            fs.patch(prep)
            fs.emit('TFORLOOP', base, 0, len(names))
            back = fs.jump()
            fs.patch(back, prep + 1)
        del fs.actives[nactive:]
        fs.top = base
        for b in scope.breaks:
            fs.patch(b)

    def function_statement(self):
        # function a.b.c:m(params) ... end
        fs = self.fs
        self.expect('kw', 'function')
        name = self.name()
        target = fs.resolve(name)
        is_method = False
        if self.check('op', '.') or self.check('op', ':'):
            base = fs.reg()
            self.load(target, base)
            while True:
                if self.accept('op', '.'):
                    key = self.name()
                elif self.accept('op', ':'):
                    key = self.name()
                    is_method = True
                else:
                    break
                if self.check('op', '.') or self.check('op', ':'):
                    fs.emit('GETTABLE', base, base, self.rk_const(key))
                else:
                    target = ('index', base, self.rk_const(key))
                    break
                if is_method:
                    self.error("':' must come last in a function name")
        r = fs.reg()
        self.function_body(r, is_method)
        self.store(target, r)

    def function_body(self, into, is_method):
        """parses (params) block end and emits CLOSURE into register `into`"""
        self.expect('op', '(')
        params = ['self'] if is_method else []
        if not self.check('op', ')'):
            while True:
                if self.check('op', '...'):
                    self.error('varargs are not supported')
                params.append(self.name())
                if not self.accept('op', ','):
                    break
        self.expect('op', ')')
        parent = self.fs
        child = FuncState(parent, params)
        self.fs = child
        self.block()
        self.expect('kw', 'end')
        child.emit('RETURN', 0, 1)
        self.fs = parent
        parent.protos.append(child)
        parent.emit_bx('CLOSURE', into, len(parent.protos) - 1)
        for _, kind, idx in child.upvals:
            parent.emit('MOVE' if kind == 'local' else 'GETUPVAL', 0, idx)

    def expr_statement(self):
        fs = self.fs
        targets = []
        while True:
            target, was_call = self.suffixed()
            if was_call:
                if not targets and not (self.check('op', ',') or self.check('op', '=')):
                    return
                self.error('cannot assign to a call')
            if target[0] == 'value':
                self.error('syntax error near ' + repr(self.peek()[1]))
            targets.append(target)
            if not self.accept('op', ','):
                break
        if not self.accept('op', '='):
            self.error("expected '=' or a call")
        first = fs.top
        self.exprlist_adjust(len(targets))
        for i in reversed(range(len(targets))):
            self.store(targets[i], first + i)

    # ------------------------------------------------------------ lvalues and loads
    def rk_const(self, value):
        fs = self.fs
        idx = fs.const(value)
        if idx <= MAXRK:
            return idx | BITRK
        r = fs.reg()
        fs.emit_bx('LOADK', r, idx)
        return r

    def load(self, place, into):
        """puts a pending place ('local'|'upval'|'global'|'index'|'value') into a register"""
        fs = self.fs
        kind = place[0]
        if kind == 'local':
            if place[1] != into:
                fs.emit('MOVE', into, place[1])
        elif kind == 'upval':
            fs.emit('GETUPVAL', into, place[1])
        elif kind == 'global':
            fs.emit_bx('GETGLOBAL', into, fs.const(place[1]))
        elif kind == 'index':
            fs.emit('GETTABLE', into, place[1], place[2])
        elif kind == 'value':
            if place[1] != into:
                fs.emit('MOVE', into, place[1])

    def store(self, place, reg):
        fs = self.fs
        kind = place[0]
        if kind == 'local':
            if place[1] != reg:
                fs.emit('MOVE', place[1], reg)
        elif kind == 'upval':
            fs.emit('SETUPVAL', reg, place[1])
        elif kind == 'global':
            fs.emit_bx('SETGLOBAL', reg, fs.const(place[1]))
        elif kind == 'index':
            fs.emit('SETTABLE', place[1], place[2], reg)
        else:
            self.error('cannot assign to this')

    def suffixed(self):
        """name or (expr) followed by .x [e] :m(args) (args); returns (place, was_call). The
        place's registers stay reserved (fs.top is above them) until it is loaded or stored."""
        fs = self.fs
        if self.accept('op', '('):
            r = self.expr()
            self.expect('op', ')')
            place = ('value', r)
        else:
            place = fs.resolve(self.name())
        was_call = False
        while True:
            if self.check('op', '.') or self.check('op', '[') or self.check('op', ':') \
                    or self.check('op', '(') or self.check('str') or self.check('op', '{'):
                if place[0] == 'local' and (self.check('op', '.') or self.check('op', '[')):
                    base = place[1]           # index a local table in place
                else:
                    base = self.place_reg(place)
                    self.load(place, base)
                    fs.top = base + 1
                if self.accept('op', '.'):
                    place = ('index', base, self.rk_const(self.name()))
                elif self.accept('op', '['):
                    key = self.expr_rk()
                    self.expect('op', ']')
                    place = ('index', base, key)
                elif self.accept('op', ':'):
                    method = self.name()
                    fs.reg()                  # self at base+1
                    fs.emit('SELF', base, base, self.rk_const(method))
                    fs.top = base + 2
                    n = self.call_args()
                    fs.emit('CALL', base, n + 2, 2)
                    fs.top = base + 1
                    place = ('value', base)
                else:
                    n = self.call_args()
                    fs.emit('CALL', base, n + 1, 2)
                    fs.top = base + 1
                    place = ('value', base)
                was_call = place[0] == 'value'
            else:
                return place, was_call

    def place_reg(self, place):
        """the register a place's value goes into when it is extended: the temporary it
        already uses (a call result, or the table of an index), else a fresh one"""
        fs = self.fs
        if place[0] == 'value' and place[1] == fs.top - 1:
            return place[1]
        if place[0] == 'index' and place[1] >= fs.locals_top():
            fs.top = place[1] + 1             # the key register, if any, is free again
            return place[1]
        return fs.reg()

    def call_args(self):
        """(args), "string" or {table}; values go to consecutive registers from fs.top"""
        if self.check('str'):
            fs = self.fs
            fs.emit_bx('LOADK', fs.reg(), fs.const(self.next()[1]))
            return 1
        if self.check('op', '{'):
            self.table(self.fs.reg())
            return 1
        self.expect('op', '(')
        n = 0
        if not self.check('op', ')'):
            n = self.exprlist()
        self.expect('op', ')')
        return n

    # ------------------------------------------------------------ expressions
    def expr(self):
        """compiles an expression into a fresh register (fs.top) and returns it; afterwards
        fs.top is that register + 1"""
        return self.subexpr(0)

    def expr_rk(self):
        """a constant as an RK operand when possible, else a register"""
        k, v, _ = self.peek()
        if k in ('str', 'num') and self.peek(1)[0] == 'op' and self.peek(1)[1] in (']', ',', ')', '}', ';'):
            if len(self.fs.k) < MAXRK:
                self.i += 1
                return self.fs.const(v) | BITRK
        return self.expr()

    def subexpr(self, limit):
        fs = self.fs
        r = fs.top
        k, v, _ = self.peek()
        if (k == 'kw' and v == 'not') or (k == 'op' and v in ('-', '#')):
            self.i += 1
            if v == '-' and self.check('num') and not (self.peek(1)[0] == 'op' and self.peek(1)[1] == '^'):
                fs.emit_bx('LOADK', fs.reg(), fs.const(-self.next()[1]))
            else:
                self.subexpr(UNARY_PRIORITY)
                fs.emit({'not': 'NOT', '-': 'UNM', '#': 'LEN'}[v], r, r)
            fs.top = r + 1
        else:
            self.simple(r)
        while True:
            k, v, _ = self.peek()
            op = v if (k == 'op' or (k == 'kw' and v in ('and', 'or'))) and v in BINARY else None
            if op is None or BINARY[op][0] <= limit:
                return r
            self.i += 1
            right = BINARY[op][1]
            if op in ('and', 'or'):
                fs.emit('TEST', r, 0, 0 if op == 'and' else 1)
                skip = fs.jump()
                r2 = self.subexpr(right)
                fs.emit('MOVE', r, r2)
                fs.top = r + 1
                fs.patch(skip)
                continue
            r2 = self.subexpr(right)
            if op in ARITH:
                fs.emit(ARITH[op], r, r, r2)
            elif op == '..':
                fs.emit('CONCAT', r, r, r2)
            else:
                # comparison -> boolean in r
                a, b, cmp, cond = r, r2, None, 1
                if op == '==':
                    cmp = 'EQ'
                elif op == '~=':
                    cmp, cond = 'EQ', 0
                elif op == '<':
                    cmp = 'LT'
                elif op == '<=':
                    cmp = 'LE'
                elif op == '>':
                    cmp, a, b = 'LT', r2, r
                else:
                    cmp, a, b = 'LE', r2, r
                fs.emit(cmp, cond, a, b)
                fs.emit_sbx('JMP', 0, 1)
                fs.emit('LOADBOOL', r, 0, 1)
                fs.emit('LOADBOOL', r, 1, 0)
            fs.top = r + 1

    def simple(self, r):
        """a simple expression (no binary operator) into register r == fs.top"""
        fs = self.fs
        k, v, _ = self.peek()
        if k in ('num', 'str'):
            self.i += 1
            fs.emit_bx('LOADK', fs.reg(), fs.const(v))
            return
        if k == 'kw' and v in ('nil', 'true', 'false'):
            self.i += 1
            fs.reg()
            if v == 'nil':
                fs.emit('LOADNIL', r, r)
            else:
                fs.emit('LOADBOOL', r, 1 if v == 'true' else 0, 0)
            return
        if k == 'kw' and v == 'function':
            self.i += 1
            self.function_body(fs.reg(), is_method=False)
            return
        if k == 'op' and v == '{':
            self.table(fs.reg())
            return
        if k == 'op' and v == '...':
            self.error('varargs are not supported')
        place, _ = self.suffixed()
        self.load(place, r)
        fs.top = r + 1
        fs.maxstack = max(fs.maxstack, fs.top)

    def table(self, r):
        """{ ... } into register r (already reserved)"""
        fs = self.fs
        self.expect('op', '{')
        new = fs.emit('NEWTABLE', r, 0, 0)
        pending = 0
        batch = 1
        nhash = 0
        while not self.check('op', '}'):
            if self.check('name') and self.peek(1)[0] == 'op' and self.peek(1)[1] == '=':
                key = self.rk_const(self.name())
                self.expect('op', '=')
                val = self.expr_rk()
                fs.emit('SETTABLE', r, key, val)
                nhash += 1
            elif self.accept('op', '['):
                key = self.expr_rk()
                self.expect('op', ']')
                self.expect('op', '=')
                val = self.expr_rk()
                fs.emit('SETTABLE', r, key, val)
                nhash += 1
            else:
                self.expr()
                pending += 1
                if pending == FIELDS_PER_FLUSH:
                    fs.emit('SETLIST', r, pending, batch)
                    batch += 1
                    pending = 0
            fs.top = r + 1 + pending
            if not (self.accept('op', ',') or self.accept('op', ';')):
                break
        self.expect('op', '}')
        if pending:
            fs.emit('SETLIST', r, pending, batch)
        narray = (batch - 1) * FIELDS_PER_FLUSH + pending
        fs.code[new] |= (int2fb(narray) << 23) | (int2fb(nhash) << 14)   # size hints
        fs.top = r + 1


def int2fb(x):
    """lobject.c luaO_int2fb: a size as a 'floating point byte' (eeeeexxx)"""
    e = 0
    while x >= 16:
        x = (x + 1) >> 1
        e += 1
    return x if x < 8 else ((e + 1) << 3) | (x - 8)


def dump_function(fs, source):
    def s(b):
        return struct.pack('>I', len(b) + 1) + b + b'\0'
    out = (s(source) if source else struct.pack('>I', 0)) + struct.pack('>ii', 0, 0)
    out += bytes([len(fs.upvals), fs.nparams, 2 if source else 0, max(fs.maxstack, 2)])
    out += struct.pack('>i', len(fs.code)) + b''.join(struct.pack('>I', x) for x in fs.code)
    out += struct.pack('>i', len(fs.k))
    for v in fs.k:
        if v is None:
            out += b'\0'
        elif isinstance(v, bool):
            out += bytes([1, 1 if v else 0])
        elif isinstance(v, float):
            out += b'\3' + struct.pack('>f', v)
        else:
            out += b'\4' + s(v.encode('utf-8'))
    out += struct.pack('>i', len(fs.protos)) + b''.join(dump_function(p, None) for p in fs.protos)
    out += struct.pack('>iii', 0, 0, 0)          # lineinfo, locvars, upvalue names
    return out


def dump(fs):
    return bytes([0x1B, 0x4C, 0x75, 0x61, 0x51, 0, 0, 4, 4, 4, 4, 0]) + dump_function(fs, b'=debug')


def compile_bytes(src):
    return dump(Compiler(src).compile())


def compile_hex(src):
    return compile_bytes(src).hex()


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '-f':
        with open(sys.argv[2], encoding='utf-8') as f:
            print(compile_hex(f.read()))
    else:
        print(compile_hex(sys.argv[1]))
