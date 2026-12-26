// TDD unit tests for browser client P0/P1 hardening
const fs = require('fs');
const assert = require('assert');

const html = fs.readFileSync('src/UserlandServer/index.html', 'utf8');
const scripts = [...html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g)]
    .map(m => m[1])
    .filter(s => s.trim().length > 0)
    .join('\n');

// 1. Safe localStorage wrappers
assert(scripts.includes('function safeGetStorage(') && scripts.includes('function safeSetStorage('),
    'Expected try/catch localStorage wrappers safeGetStorage/safeSetStorage');

// 2. Deferred retry in recoverVideoDecoder when throttled
const recMatch = scripts.match(/function recoverVideoDecoder[\s\S]*?\n        \}/);
assert(recMatch && recMatch[0].includes('setTimeout('),
    'Expected recoverVideoDecoder() to schedule a deferred retry when throttled');

// 3. VideoFrame.close() in try/finally
assert(scripts.includes('finally {\n                        frame.close();') ||
       scripts.includes('finally { frame.close(); }'),
    'Expected frame.close() inside try/finally');

// 4. Inbound PNG size cap
assert(scripts.includes('imgBytes.length <= MAX_CLIPBOARD_IMAGE_BYTES'),
    'Expected MAX_CLIPBOARD_IMAGE_BYTES check on inbound clipboard PNGs');

// 5. CSRF custom header on API POSTs
assert(scripts.includes('X-Requested-With'),
    'Expected X-Requested-With header on API POST requests');

// 6. No 404 manifest.json link
assert(!html.includes('href="manifest.json"'),
    'Expected broken manifest.json link to be removed');

console.log('[PASS] test_client_hardening.js');
