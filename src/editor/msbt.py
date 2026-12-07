"""Minimal MSBT reader (Nintendo message files): label -> text, for LBL1 + TXT2 (UTF-16LE). Control tags (0x0E ...) are dropped.

usage as a module: read(path) -> dict. A .zst file is decompressed first.
"""
import struct
import sys


def _hash_unused():
    pass


def read(path):
    data = open(path, 'rb').read()
    if path.endswith('.zst'):
        import zstandard
        data = zstandard.ZstdDecompressor().decompress(data, max_output_size=64 << 20)
    assert data[:8] == b'MsgStdBn', data[:8]
    bom = data[8:10]
    end = '<' if bom == b'\xff\xfe' else '>'
    utf8 = data[0x0c] == 0
    n_sections = struct.unpack_from(end + 'H', data, 0x0e)[0]
    off = 0x20
    labels, texts = {}, []
    for _ in range(n_sections):
        magic = data[off:off + 4]
        size = struct.unpack_from(end + 'I', data, off + 4)[0]
        body = off + 0x10
        if magic == b'LBL1':
            count = struct.unpack_from(end + 'I', data, body)[0]
            for i in range(count):
                n, first = struct.unpack_from(end + 'II', data, body + 4 + 8 * i)
                p = body + first
                for _ in range(n):
                    ln = data[p]
                    name = data[p + 1:p + 1 + ln].decode('utf-8', 'replace')
                    idx = struct.unpack_from(end + 'I', data, p + 1 + ln)[0]
                    labels[name] = idx
                    p += 1 + ln + 4
        elif magic == b'TXT2':
            count = struct.unpack_from(end + 'I', data, body)[0]
            offs = [struct.unpack_from(end + 'I', data, body + 4 + 4 * i)[0] for i in range(count)]
            for i, o in enumerate(offs):
                s = body + o
                e = body + offs[i + 1] if i + 1 < count else body + size
                raw = data[s:e]
                chars, j = [], 0
                step = 1 if utf8 else 2
                buf = bytearray()
                while j + step <= len(raw):
                    c = raw[j] if utf8 else struct.unpack_from(end + 'H', raw, j)[0]
                    j += step
                    if c == 0:
                        break
                    if c == 0x0e:                       # tag: group, type, param size (u16 each), params
                        g, t, ps = struct.unpack_from(end + 'HHH', raw, j)
                        j += 6 + ps
                        continue
                    if c == 0x0f:                       # tag end
                        j += 4
                        continue
                    if utf8:
                        buf.append(c)
                    else:
                        chars.append(chr(c))
                if utf8:
                    chars = [buf.decode('utf-8', 'replace')]
                texts.append(''.join(chars))
        off = body + ((size + 15) & ~15)
    return {name: texts[i] for name, i in labels.items() if i < len(texts)}


if __name__ == '__main__':
    d = read(sys.argv[1])
    print(len(d), 'messages')
    for k in list(d)[:int(sys.argv[2]) if len(sys.argv) > 2 else 20]:
        print(repr(k), '->', repr(d[k]))
