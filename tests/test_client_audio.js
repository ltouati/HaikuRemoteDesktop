// Unit tests for Iteration 2 client Opus audio framing and UI controls
const fs = require('fs');
const assert = require('assert');

const html = fs.readFileSync('src/UserlandServer/index.html', 'utf8');
const scripts = [...html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g)]
    .map(m => m[1])
    .filter(s => s.trim().length > 0)
    .join('\n');

const fnMatch = scripts.match(/function isAudioPacket[\s\S]*?\n        \}/);
if (!fnMatch) {
    console.error('FAIL: isAudioPacket() not yet implemented in index.html');
    process.exit(1);
}

const isAudioPacket = new Function(`${fnMatch[0]}; return isAudioPacket;`)();

// Audio packet: [0x02] + [opus bytes] + [0xA0, 0xD1, 0x0F, 0xF0]
const audioPkt = new Uint8Array([0x02, 0xFC, 0x11, 0x22, 0xA0, 0xD1, 0x0F, 0xF0]);
assert.strictEqual(isAudioPacket(audioPkt), true);

// Video packet: [0x01] + [h264 bytes] + [0xDE, 0xAD, 0xBE, 0xEF]
const videoPkt = new Uint8Array([0x01, 0x00, 0x00, 0x00, 0x01, 0xDE, 0xAD, 0xBE, 0xEF]);
assert.strictEqual(isAudioPacket(videoPkt), false);

// Too short
assert.strictEqual(isAudioPacket(new Uint8Array([0x02, 0xA0, 0xD1, 0x0F, 0xF0])), false);

// UI controls, WebCodecs AudioDecoder, and sendEvent audio routing present
assert(html.includes('id="opt-audio-enable"'), 'Expected audio enable toggle in sidebar');
assert(html.includes('id="opt-audio-volume"'), 'Expected audio volume slider in sidebar');
assert(scripts.includes('AudioDecoder'), 'Expected WebCodecs AudioDecoder support');
assert(scripts.includes('payload.audio') && scripts.includes('cleanPayload.type = 9'),
    'Expected sendEvent() to route payload.audio as InputEvent type 9');
assert(scripts.includes("haiku_audio_enabled") && scripts.includes("haiku_audio_volume"),
    'Expected audio preferences to be persisted in localStorage');

console.log('[PASS] test_client_audio.js');
