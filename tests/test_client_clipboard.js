// Unit tests for Iteration 3 client PNG clipboard helpers
const fs = require('fs');
const assert = require('assert');

const html = fs.readFileSync('src/UserlandServer/index.html', 'utf8');
const scripts = [...html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g)]
    .map(m => m[1])
    .filter(s => s.trim().length > 0)
    .join('\n');

const pngMatch = scripts.match(/function isPngBytes[\s\S]*?\n        \}/);
const hashMatch = scripts.match(/function hashBytesFNV1a[\s\S]*?\n        \}/);
if (!pngMatch || !hashMatch) {
    console.error('FAIL: isPngBytes() / hashBytesFNV1a() not yet implemented in index.html');
    process.exit(1);
}

const isPngBytes = new Function(`${pngMatch[0]}; return isPngBytes;`)();
const hashBytesFNV1a = new Function(`${hashMatch[0]}; return hashBytesFNV1a;`)();

const validPng = new Uint8Array([0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 1, 2, 3, 4]);
const badBytes = new Uint8Array([0xFF, 0xD8, 0xFF, 0xE0, 1, 2, 3, 4]);

assert.strictEqual(isPngBytes(validPng), true);
assert.strictEqual(isPngBytes(badBytes), false);
assert.strictEqual(isPngBytes(new Uint8Array([0x89, 0x50])), false);

const h1 = hashBytesFNV1a(validPng);
const h2 = hashBytesFNV1a(new Uint8Array(validPng));
const h3 = hashBytesFNV1a(badBytes);
assert.strictEqual(h1, h2);
assert.notStrictEqual(h1, h3);

assert(scripts.includes('ClipboardItem'), 'Expected ClipboardItem PNG write support');
assert(scripts.includes('sendClipboardImage'), 'Expected sendClipboardImage helper');

console.log('[PASS] test_client_clipboard.js');
