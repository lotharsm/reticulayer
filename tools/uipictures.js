// uipictures.js: writes the paths of uipictures.h packed or as plain numbers (picredraw.h says how both are read).
// usage: node tools/uipictures.js unpack|pack uipictures.h
// To change a picture's shapes: unpack, edit, pack. Coordinates are kept to 1/100 texel; a path with finer ones, and all
// commands but M, L and C, stay plain numbers.
const fs = require('fs');

const kOne = 66;  // values below take one letter (picredraw.h: Parser::Packed)
const kLetters = [];
for (let c = 36; c < 127; ++c) if (!':;?\\'.includes(String.fromCharCode(c))) kLetters.push(String.fromCharCode(c));
const kBase = kLetters.length;

function letters(v) {
    let z = v < 0 ? -2 * v - 1 : 2 * v;
    if (z < kOne) return kLetters[z];
    z -= kOne;
    if (z < (kBase - 1 - kOne) * kBase) return kLetters[kOne + Math.floor(z / kBase)] + kLetters[z % kBase];
    z -= (kBase - 1 - kOne) * kBase;
    if (z >= kBase ** 3) throw new Error('coordinate too large');
    return kLetters[kBase - 1] + kLetters[Math.floor(z / kBase / kBase)] + kLetters[Math.floor(z / kBase) % kBase] + kLetters[z % kBase];
}

// a path as a list: [command, numbers] (one per point or curve) or ['Z'], ['|']
function read(path) {
    const t = path.match(/[mlc][^ ]*|[A-Za-z|]|-?(?:\d+\.?\d*|\.\d+)/g) || [];
    const at = { x: 0, y: 0 }, out = [];
    let cmd = '';
    for (let i = 0; i < t.length;) {
        if (/^[mlc]/.test(t[i])) {
            unletter(t[i++], at, out);
            cmd = '';
            continue;
        }
        if (/[A-Za-z|]/.test(t[i])) {
            cmd = t[i++];
            if (cmd === 'Z' || cmd === '|') {
                out.push([cmd]);
                continue;
            }
        }
        const n = { M: 2, L: 2, C: 6, E: 4, R: 5, T: 9 }[cmd];
        if (!n || i + n > t.length) throw new Error('not a path: ' + path.slice(0, 60));
        out.push([cmd, t.slice(i, i += n)]);
        if (cmd === 'M') cmd = 'L';
    }
    return out;
}

function unletter(run, at, out) {
    const cmd = run[0].toUpperCase();
    let i = 1, dx = 0, dy = 0;
    const digit = () => kLetters.indexOf(run[i++]);
    const value = () => {
        let z = digit();
        if (z === kBase - 1) z = kOne + (kBase - 1 - kOne) * kBase + (digit() * kBase + digit()) * kBase + digit();
        else if (z >= kOne) z = kOne + (z - kOne) * kBase + digit();
        return z & 1 ? -(z + 1) / 2 : z / 2;
    };
    for (let n = []; i < run.length;) {
        const x = value(), y = value();
        if (cmd === 'C') dx += x, dy += y;
        else dx = x, dy = y;
        at.x += dx, at.y += dy;
        n.push(String(at.x / 100), String(at.y / 100));
        if (n.length === (cmd === 'C' ? 6 : 2)) out.push([cmd, n]), n = [];
    }
}

function plain(list) {
    let s = '', last = '';
    for (const [cmd, n] of list) {
        s += (s && ' ') + (cmd === last && cmd === 'L' ? '' : cmd + (n ? ' ' : '')) + (n ? n.join(' ') : '');
        last = cmd;
    }
    return s;
}

function pack(list) {
    const fine = ([cmd, n]) => 'MLC'.includes(cmd) && n.some(v => Math.abs(v * 100 - Math.round(v * 100)) > 1e-6);
    if (list.some(fine)) return plain(list);
    let s = '', last = '', x = 0, y = 0, dx = 0, dy = 0;
    for (const [cmd, n] of list) {
        if (!'MLC'.includes(cmd)) {
            s += (s && ' ') + cmd + (n ? ' ' + n.join(' ') : '');
            last = '';
            continue;
        }
        if (cmd !== last) s += (s && ' ') + cmd.toLowerCase(), dx = dy = 0;
        last = cmd;
        for (let i = 0; i < n.length; i += 2) {
            const nx = Math.round(n[i] * 100) - x, ny = Math.round(n[i + 1] * 100) - y;
            s += cmd === 'C' ? letters(nx - dx) + letters(ny - dy) : letters(nx) + letters(ny);
            x += nx, y += ny, dx = nx, dy = ny;
        }
    }
    return s;
}

function convert(text, write) {
    // a picture: its line of numbers, then its shapes as string literals up to the closing brace
    return text.replace(/(\n    \{"[^\n]*,\n)((?:     "[^"\n]*"\n)*     "[^"\n]*")\}/g, (all, head, strings) => {
        const shapes = [...strings.matchAll(/"([^"\n]*)"/g)].map(m => m[1]).join('');
        const parts = shapes.split(';').map(part => {
            const m = /^(\s*[%+]?\s*[^\s]:)(.*)$/.exec(part);
            return m ? m[1] + write(read(m[2])) : part;
        });
        return head + parts.join(';').match(/.{1,112}/g).map(l => `     "${l}"`).join('\n') + '}';
    });
}

module.exports = { convert, plain, pack, read };
if (require.main === module) {
    const [, , mode, file] = process.argv;
    if (!file || (mode !== 'pack' && mode !== 'unpack')) {
        console.log('usage: node tools/uipictures.js unpack|pack uipictures.h');
        process.exit(1);
    }
    fs.writeFileSync(file, convert(fs.readFileSync(file, 'latin1'), mode === 'pack' ? pack : plain), 'latin1');
}
