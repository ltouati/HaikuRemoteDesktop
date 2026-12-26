// Unit tests for Iteration 1 client modifier mapping & breadcrumb helpers
const fs = require('fs');
const assert = require('assert');

const html = fs.readFileSync('src/UserlandServer/index.html', 'utf8');
const scripts = [...html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g)]
    .map(m => m[1])
    .filter(s => s.trim().length > 0)
    .join('\n');

const resMatch = scripts.match(/function resolveKeymapPreset[\s\S]*?\n        \}/);
const fnMatch = scripts.match(/function mapClientModifiers[\s\S]*?\n        \}/);
if (!resMatch || !fnMatch) {
    console.error("FAIL: mapClientModifiers() / resolveKeymapPreset() not yet implemented in index.html");
    process.exit(1);
}

const mapClientModifiers = new Function(`${resMatch[0]}\n${fnMatch[0]}; return mapClientModifiers;`)();

const B_SHIFT   = 0x0001;
const B_CMD     = 0x0002;
const B_CTRL    = 0x0004;
const B_OPTION  = 0x0008;

// mac preset: Cmd -> B_COMMAND_KEY, Ctrl -> B_CONTROL_KEY, Option -> B_OPTION_KEY
assert.strictEqual(mapClientModifiers({ shiftKey: false, ctrlKey: false, altKey: false, metaKey: true }, 'mac'), B_CMD);
assert.strictEqual(mapClientModifiers({ shiftKey: false, ctrlKey: true,  altKey: false, metaKey: false }, 'mac'), B_CTRL);
assert.strictEqual(mapClientModifiers({ shiftKey: false, ctrlKey: false, altKey: true,  metaKey: false }, 'mac'), B_OPTION);
assert.strictEqual(mapClientModifiers({ shiftKey: true,  ctrlKey: false, altKey: false, metaKey: true }, 'mac'), B_SHIFT | B_CMD);

// pc (Haiku native) preset: Alt -> B_COMMAND_KEY, Ctrl -> B_CONTROL_KEY, Meta -> B_OPTION_KEY
assert.strictEqual(mapClientModifiers({ shiftKey: false, ctrlKey: false, altKey: true,  metaKey: false }, 'pc'), B_CMD);
assert.strictEqual(mapClientModifiers({ shiftKey: false, ctrlKey: true,  altKey: false, metaKey: false }, 'pc'), B_CTRL);
assert.strictEqual(mapClientModifiers({ shiftKey: false, ctrlKey: false, altKey: false, metaKey: true }, 'pc'), B_OPTION);

// ctrl_as_cmd preset: Ctrl -> B_COMMAND_KEY (copy/paste muscle memory), Alt -> B_CONTROL_KEY
assert.strictEqual(mapClientModifiers({ shiftKey: false, ctrlKey: true,  altKey: false, metaKey: false }, 'ctrl_as_cmd'), B_CMD);
assert.strictEqual(mapClientModifiers({ shiftKey: false, ctrlKey: false, altKey: true,  metaKey: false }, 'ctrl_as_cmd'), B_CTRL);

console.log("[PASS] test_client_modifiers.js");
