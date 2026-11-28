# SPDX-License-Identifier: MIT
import re, sys
txt = open(sys.argv[1]).read()
funcs = {}
cur = None
for line in txt.splitlines():
    m = re.match(r'^((?:t_|two_|store_)\w+):', line)
    if m: cur = m.group(1); funcs[cur] = []; continue
    s = line.strip()
    if cur and s and not s.startswith(('.', '#', ';')):
        funcs[cur].append(s)
exp = {
 't_readb': r'movzbl\s+\(%rdi\), %eax', 't_readw': r'movzwl\s+\(%rdi\), %eax',
 't_readl': r'movl\s+\(%rdi\), %eax',   't_readq': r'movq\s+\(%rdi\), %rax',
 't_writeb': r'movb\s+%dil, \(%rsi\)',  't_writew': r'movw\s+%di, \(%rsi\)',
 't_writel': r'movl\s+%edi, \(%rsi\)',  't_writeq': r'movq\s+%rdi, \(%rsi\)',
 't_wmb': r'sfence', 't_rmb': r'lfence',
}
bad = 0
for f, pat in exp.items():
    body = [l for l in funcs.get(f, []) if not l.startswith('ret')]
    ok = len(body) == 1 and re.fullmatch(pat, body[0])
    print(('ok  ' if ok else 'FAIL'), f, '|', '; '.join(body))
    bad += not ok
def body(f): return [l for l in funcs.get(f, []) if not l.startswith('ret')]
def check(name, ok, why):
    global bad
    print(('ok  ' if ok else 'FAIL'), name, '|', why); bad += not ok
b = body('two_reads')
check('two_reads', sum(1 for l in b if re.match(r'(movl|addl)\s+\(%rdi\)', l)) == 2, 'expect 2 loads of (%rdi) (mov or folded add)')
b = body('two_writes')
w = [l for l in b if re.match(r'movl\s+\$[12], \(%rdi\)', l)]
check('two_writes', len(w) == 2 and w[0].startswith('movl\t$1') and w[1].startswith('movl\t$2'), 'expect movl $1 then movl $2, in order')
b = body('store_write_load')
idx = {k: next((i for i, l in enumerate(b) if re.search(pat, l)), -1) for k, pat in
       [('ram', r'movl\s+\$7, \(%rdi\)'), ('wr', r'movl\s+\$5, \(%rsi\)'), ('rd', r'(movl|addl)\s+\(%rdx\)')]}
reload_ = [i for i, l in enumerate(b) if re.search(r'\(%rdi\)', l) and i > idx['rd'] >= 0]
check('store_write_load', -1 not in idx.values() and idx['ram'] < idx['wr'] < idx['rd'] and reload_,
      'order ram-store < writel < readl, then *ram reloaded (%s)' % idx)
sys.exit(1 if bad else 0)
