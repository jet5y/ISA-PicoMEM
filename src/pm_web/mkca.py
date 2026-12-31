# Makes ca_table.h (the certificate authorities trusted by the PicoMEM) from Mozilla's list : https://curl.se/ca/cacert.pem (MPL 2.0)
# Use : python -I mkca.py cacert.pem
import base64, os, re, sys
def tlv(b, i):
    n = b[i+1]; h = 2
    if n & 128:
        k = n & 127; n = int.from_bytes(b[i+2:i+2+k], 'big'); h += k
    return i + h, i + h + n
def subject(c):
    a, _ = tlv(c, 0); a, _ = tlv(c, a)                 # Certificate, tbsCertificate
    if c[a] == 0xA0: a = tlv(c, a)[1]                  # Version
    for _ in range(4): a = tlv(c, a)[1]                # Serial, algorithm, issuer, validity
    return c[a:tlv(c, a)[1]]
def fnv(b):
    h = 2166136261
    for x in b: h = (h ^ x) * 16777619 & 0xFFFFFFFF
    return h
text = open(sys.argv[1], encoding='utf-8').read()
date = re.search(r'as of: (.*)', text).group(1)
certs = sorted((fnv(subject(c)), c) for c in (base64.b64decode(m) for m in re.findall(r'-----BEGIN CERTIFICATE-----(.*?)-----END', text, re.S)))
data = b''.join(c for _, c in certs)
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ca_table.h'), 'w', newline='\n') as f:
    f.write('// Made by mkca.py from the list of Mozilla (MPL 2.0), %s\n#define CA_COUNT %du\n' % (date, len(certs)))
    f.write('static const struct { uint32_t hash, at; uint16_t len; } ca_list[CA_COUNT] = {\n')
    at = 0
    for h, c in certs: f.write('{0x%08Xu,%d,%d},\n' % (h, at, len(c))); at += len(c)
    f.write('};\nstatic const uint8_t ca_data[%d] = {\n' % len(data))
    for i in range(0, len(data), 32): f.write(','.join(map(str, data[i:i+32])) + ',\n')
    f.write('};\n')
print(len(certs), 'certificates', len(data), 'bytes')
