// Unit tests for WebCodecs VP9 codec string and decoder error auto-recovery
const fs = require('fs');
const assert = require('assert');

const html = fs.readFileSync('src/UserlandServer/index.html', 'utf8');
const scripts = [...html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g)]
    .map(m => m[1])
    .filter(s => s.trim().length > 0)
    .join('\n');

const wcMatch = scripts.match(/function webCodecsStringFor[\s\S]*?\n        \}/);
assert(wcMatch, 'webCodecsStringFor() not found in index.html');
const webCodecsStringFor = new Function(`${wcMatch[0]}; return webCodecsStringFor;`)();

// 1. VP9 must use Level 5.0+ (50 or 51) so >1080p desktops (2048x1280 / 2880x1800) decode reliably
const vp9Str = webCodecsStringFor('vp9');
assert(/^vp09\.00\.5[01]\.08$/.test(vp9Str),
    `Expected VP9 Level 5.0/5.1 codec string, got: ${vp9Str}`);

// 2. WebCodecs error recovery helper must exist and request a keyframe
assert(scripts.includes('function recoverVideoDecoder('),
    'Expected recoverVideoDecoder() helper for WebCodecs auto-recovery');

console.log('[PASS] test_client_webcodecs.js');
