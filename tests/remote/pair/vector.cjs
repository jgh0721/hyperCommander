// Independent interoperability fixture. All values are public test constants.
const crypto = require('node:crypto');
const hash = data => crypto.createHash('sha256').update(data).digest();
const repeat = (ch, n = 32) => Buffer.alloc(n, ch);
const secret = Buffer.from('00010203040506070809', 'hex');
const bits = (1n << 128n) | (0xc0000201n << 96n) | (42022n << 80n) | BigInt('0x' + secret.toString('hex'));
const sum = hash(Buffer.from((bits << 6n).toString(16).padStart(34, '0'), 'hex')).readUInt16BE() >>> 6;
let value = bits << 10n | BigInt(sum), code = '';
for (let i = 0; i < 28; i++, value >>= 5n) code = '0123456789ABCDEFGHJKMNPQRSTVWXYZ'[Number(value & 31n)] + code;
console.log(code.match(/.{4}/g).join('-'));
function pack(...items) {
    return Buffer.concat(items.flatMap(x => {
        const b = Buffer.from(x), len = Buffer.alloc(4);
        len.writeUInt32BE(b.length);
        return [len, b];
    }));
}
const id = repeat('i', 16);
const peer = c => [repeat(c, 16), c, c+'host', c+'user', c+'notify', c+'admin'];
const summary = pack('1', 'read', 'files', 'D:/test');
const transcript = hash(pack('HC-Pair/v1', id, repeat('a'), repeat('b'), repeat('s'), ...peer('A'), ...peer('B'), summary));
const keys = crypto.scryptSync(secret, id, 64, {N: 131072, r: 8, p: 1, maxmem: 256 << 20});
for (const [idx, role] of ['A','B'].entries()) console.log(crypto.createHmac('sha256', keys.subarray(idx*32, idx*32+32)).update(role).update(transcript).digest('hex'));
