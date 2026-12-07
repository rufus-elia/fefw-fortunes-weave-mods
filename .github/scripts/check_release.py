"""Release gate: the published files must be exactly the tested ones, and well-formed. Run from the repo root."""
import hashlib, json, os, re, sys

BUILD_ID = 'DB93B0125F4850601D61C3EDDE012F8EB2ECFE77'
MAIN_SIZE = 0x2400000          # main's image (code, data, bss): every patch address must fall inside it

def sha(p):
    with open(p, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()

ok = True
def fail(msg):
    global ok
    print('FAIL ' + msg); ok = False

tested = json.load(open('tested.json'))['files']
for path, want in tested.items():
    if not os.path.isfile(path):
        fail(f'{path}: missing'); continue
    if sha(path) != want:
        fail(f'{path}: does not match the tested build')
    else:
        print(f'ok   {path}')

shipped = sorted(os.path.relpath(os.path.join(d, f)).replace(os.sep, '/') for d, _, fs in os.walk('mods') for f in fs)
for path in shipped:
    if path not in tested:
        fail(f'{path}: not part of the tested build')

mods = sorted(d for d in os.listdir('mods') if os.path.isdir(os.path.join('mods', d)))
for m in mods:
    base = os.path.join('mods', m)
    if not os.path.isfile(os.path.join(base, 'README.txt')):
        fail(f'{m}: no README.txt')
    ex = os.path.join(base, 'exefs')
    files = os.listdir(ex) if os.path.isdir(ex) else []
    if not files:
        fail(f'{m}: nothing in exefs'); continue
    for f in files:
        p = os.path.join(ex, f)
        if f.endswith('.dll'):
            b = open(p, 'rb').read()
            pe = int.from_bytes(b[0x3c:0x40], 'little') if len(b) > 0x40 else 0
            if b[:2] != b'MZ' or b[pe:pe + 4] != b'PE\0\0' or int.from_bytes(b[pe + 4:pe + 6], 'little') != 0x8664:
                fail(f'{m}/{f}: not a Windows x64 DLL')
            elif b'nxmod_init' not in b:
                fail(f'{m}/{f}: no nxmod_init (not an Obelisk Chamber code mod)')
            else:
                print(f'ok   {m}/{f}: x64 code mod')
        elif f.endswith('.pchtxt'):
            lines = open(p, encoding='utf-8').read().splitlines()
            if not lines or lines[0].strip() != '@nsobid-' + BUILD_ID:
                fail(f'{m}/{f}: not for build {BUILD_ID}'); continue
            on, n = False, 0
            for i, l in enumerate(lines, 1):
                l = l.strip()
                if l == '@enabled': on = True; continue
                if l == '@disabled': on = False; continue
                if not on or not l or l.startswith('//'): continue
                mt = re.fullmatch(r'([0-9A-Fa-f]{8}) ([0-9A-Fa-f]+)', l)
                if not mt or len(mt.group(2)) % 8:
                    fail(f'{m}/{f}:{i}: not "ADDRESS BYTES" with whole instructions'); continue
                a, k = int(mt.group(1), 16), len(mt.group(2)) // 2
                if a % 4 or a + k > MAIN_SIZE:
                    fail(f'{m}/{f}:{i}: address {a:#x} outside the game code'); continue
                n += 1
            if not n: fail(f'{m}/{f}: no patch lines')
            else: print(f'ok   {m}/{f}: {n} patch lines')
        else:
            fail(f'{m}/{f}: unexpected file in exefs')

print(f'{len(mods)} mods, {len(shipped)} files')
sys.exit(0 if ok else 1)
