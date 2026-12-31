// Unit tests for KMS letterbox/pillarbox contentRect cropping in index.html
const fs = require('fs');
const assert = require('assert');

const html = fs.readFileSync('src/UserlandServer/index.html', 'utf8');
const scripts = [...html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g)]
    .map(m => m[1])
    .filter(s => s.trim().length > 0)
    .join('\n');

const normMatch = scripts.match(/function normalizeContentRect[\s\S]*?\n        \}/);
const cropMatch = scripts.match(/function computeSourceCropRect[\s\S]*?\n        \}/);
assert(normMatch, 'normalizeContentRect() missing in index.html');
assert(cropMatch, 'computeSourceCropRect() missing in index.html');

const { normalizeContentRect, computeSourceCropRect } = new Function(
    `${normMatch[0]}\n${cropMatch[0]}\nreturn { normalizeContentRect, computeSourceCropRect };`
)();

// 1. Default / missing / invalid rect falls back to full frame
assert.deepStrictEqual(normalizeContentRect(null), { x: 0, y: 0, w: 1, h: 1 });
assert.deepStrictEqual(normalizeContentRect(undefined), { x: 0, y: 0, w: 1, h: 1 });
assert.deepStrictEqual(normalizeContentRect({ x: -0.1, y: 0, w: 1, h: 1 }), { x: 0, y: 0, w: 1, h: 1 });
assert.deepStrictEqual(normalizeContentRect({ x: 0, y: 0, w: 0, h: 1 }), { x: 0, y: 0, w: 1, h: 1 });
assert.deepStrictEqual(normalizeContentRect({ x: NaN, y: 0, w: 1, h: 1 }), { x: 0, y: 0, w: 1, h: 1 });

// 2. Clamps w/h so x+w <= 1 and y+h <= 1
assert.deepStrictEqual(normalizeContentRect({ x: 0.2, y: 0.1, w: 0.9, h: 0.95 }), {
    x: 0.2, y: 0.1, w: 0.8, h: 0.9
});

// 3. 16:9 inside 16:10 letterbox on 1920x1072 frame
{
    const crop = computeSourceCropRect(1920, 1072, { x: 0, y: 0.05, w: 1, h: 0.9 });
    assert(crop !== null);
    assert.strictEqual(crop.sx, 0);
    assert(Math.abs(crop.sy - 53.6) < 0.01);
    assert.strictEqual(crop.sw, 1920);
    assert(Math.abs(crop.sh - 964.8) < 0.01);
}

// 4. Invalid source dimensions return null
assert.strictEqual(computeSourceCropRect(0, 1072, { x: 0, y: 0.05, w: 1, h: 0.9 }), null);
assert.strictEqual(computeSourceCropRect(1920, -1, { x: 0, y: 0.05, w: 1, h: 0.9 }), null);

// 5. Protocol wiring checks
assert(scripts.includes('config.type === "content_rect"'),
    'Expected ws.onmessage to handle content_rect messages');
assert(scripts.includes('normalizeContentRect(config.contentRect)'),
    'Expected init handler to apply config.contentRect');

console.log('[PASS] test_client_kms_crop.js');
