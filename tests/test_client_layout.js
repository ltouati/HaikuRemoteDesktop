// Unit tests for scale-to-window canvas fitting and layout constraints
const fs = require('fs');
const assert = require('assert');

const html = fs.readFileSync('src/UserlandServer/index.html', 'utf8');
const scripts = [...html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g)]
    .map(m => m[1])
    .filter(s => s.trim().length > 0)
    .join('\n');

const fitMatch = scripts.match(/function computeFittedCanvasSize[\s\S]*?\n        \}/);
if (!fitMatch) {
    console.error('FAIL: computeFittedCanvasSize() not yet implemented in index.html');
    process.exit(1);
}

const computeFittedCanvasSize = new Function(`${fitMatch[0]}; return computeFittedCanvasSize;`)();

// 1. Height-constrained windowed browser (e.g., 1728x1072 remote in 1440x750 viewport)
{
    const res = computeFittedCanvasSize(1728, 1072, 1440, 750);
    assert(res !== null);
    assert.strictEqual(res.height, 750);
    assert.strictEqual(res.width, 1208);
    assert(res.width <= 1440 && res.height <= 750);
}

// 2. Width-constrained narrow window (1920x1080 remote in 800x900 viewport)
{
    const res = computeFittedCanvasSize(1920, 1080, 800, 900);
    assert(res !== null);
    assert.strictEqual(res.width, 800);
    assert.strictEqual(res.height, 450);
    assert(res.width <= 800 && res.height <= 900);
}

// 3. Upscaling into a larger window preserves aspect ratio without clipping
{
    const res = computeFittedCanvasSize(1024, 768, 1920, 1080);
    assert(res !== null);
    assert.strictEqual(res.width, 1440);
    assert.strictEqual(res.height, 1080);
}

// 4. Exact 1:1 match
{
    const res = computeFittedCanvasSize(1920, 1080, 1920, 1080);
    assert.deepStrictEqual(res, { width: 1920, height: 1080 });
}

// 5. Invalid / zero / negative dimensions return null
assert.strictEqual(computeFittedCanvasSize(0, 1080, 1920, 1080), null);
assert.strictEqual(computeFittedCanvasSize(1920, 0, 1920, 1080), null);
assert.strictEqual(computeFittedCanvasSize(1920, 1080, 0, 1080), null);
assert.strictEqual(computeFittedCanvasSize(1920, 1080, 1920, -10), null);
assert.strictEqual(computeFittedCanvasSize(undefined, 1080, 1920, 1080), null);
assert.strictEqual(computeFittedCanvasSize(NaN, 1080, 1920, 1080), null);

// 6. Structural checks against the top/bottom truncation regression
const mainTag = html.match(/<main[^>]*id="main-container"[^>]*>/)?.[0] || '';
assert(mainTag.includes('min-h-0') && mainTag.includes('overflow-hidden'),
    'Expected #main-container to include min-h-0 and overflow-hidden');

assert(!scripts.includes("canvas.style.width = '100vw'"),
    'Fullscreen should preserve aspect ratio via updateFit() instead of stretching to 100vw/100vh');

const initMediaMatch = scripts.match(/function initMediaSource[\s\S]*?\n        \}/);
assert(initMediaMatch && initMediaMatch[0].includes('updateFit('),
    'Expected initMediaSource() to call updateFit() after setting canvas dimensions');

console.log('[PASS] test_client_layout.js');
