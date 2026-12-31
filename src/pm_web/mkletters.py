# Makes letters_table.h : what the PC shows for letters and signs that its font does not have. Run again after a change
import unicodedata as u, os
T = {}
def add(a, s):
    for c, w in zip(a, s.split()): T[ord(c)] = '' if w == '_' else w
def base(c):                                 # Nearest letter of Latin-1, or None
    d = u.normalize('NFD', c)
    if ord(d[0]) > 0xFF: return None
    for m in d[1:]:
        n = u.normalize('NFC', d[0] + m)
        if len(n) == 1 and ord(n) <= 0xFF: return n
    return d[0]
for r in ((0x180, 0x250), (0x1E00, 0x1F00)):
    for i in range(*r):
        b = base(chr(i))
        if b: T[i] = b
add('ƒƏǝəƠơƯưƀƁƊƑƓƗƘƙƚƝƤƬƮƲƳƴƵƶȺȻȼȽɃɄɆɇɈɉɌɍɎɏȣẞǄǅǆǇǈǉǊǋǌǱǲǳ', 'f E e e O o U u b B D F G I K k l N P T T V Y y Z z A C c L B U E e J j R r Y y ou SS DZ Dz dz LJ Lj lj NJ Nj nj DZ Dz dz')
add('ɐɑɒɓɔɕɖɗɘɛɜɟɠɡɢɣɤɥɦɨɪɫɬɭɯɱɲɳɴɵɸɹɺɻɾʀʁʂʃʄʈʉʊʋʌʍʎʏʐʑʒʔʕʙʜʝʟʤʧ', 'a a o b o sh d d e e e j g g G gh o y h i i l l l u m n n n o f r r r r r r s sh j t u u v u w y y z zh zh \' \' b h j l dj ch')
add('ʰʲʷʻʼʽˈˌːˑˆˇˉ˘˙˚˛˜', 'h j w \' \' \' \' , : : ^ v - _ _ ° _ ~')
cyr = dict(zip('абвгдеёжзийклмнопрстуфхцчшщъыьэюя', 'a b v g d e yo zh z i y k l m n o p r s t u f kh ts ch sh shch _ y _ e yu ya'.split()))
cyr.update(zip('ѐђѓєѕіїјљњћќѝўџґғҕҗҙқҝҟҡңҥҩҫҭүұҳҵҷҹһҽҿәөӑӗӡӯӣӷ', 'e dj gj ye dz i yi j lj nj c kj i u dz g gh gh zh z q k k q ng ng o s t u u h ts ch ch h ch ch a o a e dz u i g'.split()))
for c, w in cyr.items():
    w = '' if w == '_' else w
    T[ord(c)] = w; T[ord(c.upper())] = w[:1].upper() + w[1:]
T[0x4C0] = 'I'; T[0x4CF] = 'i'
for i in range(0x400, 0x530):
    if i in T or 0x483 <= i <= 0x489: continue
    d = u.decomposition(chr(i))
    if d and int(d.split()[0], 16) in T: T[i] = T[int(d.split()[0], 16)]
gr = dict(zip('αβγδεζηθικλμνξοπρσςτυφχψω', 'a v g d e z i th i k l m n x o p r s s t y f ch ps o'.split()))
for c, w in gr.items():
    T[ord(c)] = w
    if c != 'ς': T[ord(c.upper())] = w[:1].upper() + w[1:]
for a in range(0x370, 0x400): 
    d = u.normalize('NFD', chr(a))[0]
    if a not in T and ord(d) in T: T[a] = T[ord(d)]
for a in range(0x1F00, 0x1FFF):
    d = u.normalize('NFD', chr(a))[0]
    if ord(d) in T and u.category(chr(a))[0] == 'L': T[a] = T[ord(d)]
add('ϑϕϖϱϵ΄΅', 'th f p r e \' \'')
for i in range(0x2000, 0x200B): T[i] = ' '
add('\u2028\u2029\u202f\u205f\u3000', '_ _ _ _ _')
for c in '\u2028\u2029\u202f\u205f\u3000': T[ord(c)] = ' '
add('‐‑‒–—―‖‘’‚‛“”„‟†‡•‣․‥…‰‱′″‴‵‹›※‼‽⁃⁄⁇⁈⁉⁎−∕∖∗∘∙√∛∞∣∥∴∶∼≃≅≈≡≠≤≥≪≫⊕⊗⋅⋆⋮⋯∂∆∇∈∉∋∏∑∧∨∩∪∫∀∃∅¬∝∠⊂⊃⊆⊇⊥⟨⟩⟶⟵⟹⟺',
    '- - - - - - || \' \' , \' " " " " + ++ · &gt; . .. ... %o %oo \' " "\' \' &lt; &gt; * !! !? - / ?? ?! !? * - / \\ * ° · sqrt cbrt inf. | || :. : ~ ~= ~= ~ == != &lt;= &gt;= &lt;&lt; &gt;&gt; (+) (x) · * : ... d Delta nabla in not_in has prod sum and or cap cup int all exists 0 ¬ ~ &lt; sub sup sub= sup= _|_ &lt; &gt; --&gt; &lt;-- ==&gt; &lt;=&gt;'.replace('&lt;', '<').replace('&gt;', '>'))
add('←↑→↓↔↕↖↗↘↙↩↪↵⇐⇒⇔⇦⇨➔➜➡⬅⬆⬇⤴⤵', '<- ^ -> v <-> ^v \\ / \\ / <- -> <- <= => <=> <- -> -> -> -> <- ^ v ^ v')
add('⌃⌄⌘⌥⏎⌫■□▪▫▬▲△▴▶▷▸►▻▼▽▾◀◁◂◄◆◇◈○●◉◎◦◯★☆☎☐☑☒☰♀♂♠♣♥♦♪♫♭♯✓✔✕✖✗✘✚✦✧✱✳❌❤❮❯❰❱⭐', '^ v Cmd Alt Enter Del # # · · - ^ ^ ^ > > > > > v v v < < < < * * * o · o o · O * * Tel. [_] [x] [x] Menu f m [S] [C] [H] [D] n nn b # v v x x x x + * * * * x [H] < > < > *')
add('₠₡₢₣₤₥₦₧₨₩₪₫€₭₮₱₲₴₵₸₹₺₽₿', 'ECU C Cr FF £ m N Pts Rs W ILS d EUR K T P G UAH C T Rs TL RUB BTC')
add('℃℉№™℠℡℧℮Ω℗℞ℓℏ', '°C °F No. (TM) (SM) Tel mho e Ohm (P) Rx l h')
add('、。〃〇〈〉《》「」『』【】〔〕〖〗〜〝〟・ー', ', . " 0 < > << >> " " " " [ ] [ ] [ ] ~ " " · -')
for i in range(0x100, 0x180): T.pop(i, None)                                        # MicroWeb knows these
for a, b in ((0x2070, 0x209D), (0x2100, 0x2190), (0x2460, 0x2500), (0xFB00, 0xFB07)):     # Digits, fractions, numbers in circles, fi
    for i in range(a, b):
        if i in T or u.category(chr(i)) == 'Cn': continue
        k = u.normalize('NFKD', chr(i)).replace('\u2044', '/').replace('\u2212', '-')
        k = ''.join(x if ord(x) < 256 else T.get(ord(x), '?') for x in k if not u.combining(x))
        if '?' not in k and len(k) <= 6: T[i] = ('(' + k + ')') if 0x2460 <= i < 0x2474 else k
for i in range(0x2500, 0x25A0): T.setdefault(i, '-' if u.name(chr(i)).startswith('BOX') and 'HORIZONTAL' in u.name(chr(i)) and 'VERTICAL' not in u.name(chr(i)) and 'DOWN' not in u.name(chr(i)) and 'UP' not in u.name(chr(i)) else '|' if 'BOX' in u.name(chr(i)) and 'VERTICAL' in u.name(chr(i)) and 'HORIZONTAL' not in u.name(chr(i)) else '+' if 'BOX' in u.name(chr(i)) else '#')
T[0x2044] = '/'
T = {k: w.replace('_in', ' in') if w == 'not_in' else w for k, w in T.items()}
T[0x2610] = '[ ]'
rows = []
for k in sorted(T):
    b = T[k].encode('latin-1')
    assert len(b) <= 6 and k < 65536, (hex(k), b)
    rows.append('{%d,{%s}}' % (k, ','.join(str(x) for x in b) or '0'))
out = '// Made by mkletters.py. Unused places are 0\nstatic const struct { uint16_t code; uint8_t s[6]; } letters[] = {\n'
for i in range(0, len(rows), 12): out += ','.join(rows[i:i + 12]) + ',\n'
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'letters_table.h'), 'w', newline='\n').write(out + '};\n')
print(len(rows), 'letters', len(rows) * 8, 'bytes')
