import fs from 'node:fs';

function readWav(file) {
	const buf = fs.readFileSync(file);
	if (buf.toString('ascii', 0, 4) !== 'RIFF' || buf.toString('ascii', 8, 12) !== 'WAVE') {
		throw new Error(`${file}: not a RIFF/WAVE file`);
	}
	let pos = 12;
	let fmt = null;
	let data = null;
	while (pos + 8 <= buf.length) {
		const id = buf.toString('ascii', pos, pos + 4);
		const size = buf.readUInt32LE(pos + 4);
		const body = pos + 8;
		if (id === 'fmt ') {
			fmt = {
				format: buf.readUInt16LE(body),
				channels: buf.readUInt16LE(body + 2),
				sampleRate: buf.readUInt32LE(body + 4),
				bits: buf.readUInt16LE(body + 14)
			};
		} else if (id === 'data') {
			data = buf.subarray(body, Math.min(buf.length, body + size));
		}
		pos = body + size + (size & 1);
	}
	if (!fmt || !data) throw new Error(`${file}: missing fmt/data chunk`);
	let values;
	if (fmt.format === 3 && fmt.bits === 32) {
		values = new Float32Array(data.buffer, data.byteOffset, Math.floor(data.byteLength / 4));
	} else if (fmt.format === 1 && fmt.bits === 16) {
		const n = Math.floor(data.byteLength / 2);
		values = new Float32Array(n);
		for (let i = 0; i < n; i++) values[i] = data.readInt16LE(i * 2) / 32768;
	} else if (fmt.format === 1 && fmt.bits === 24) {
		const n = Math.floor(data.byteLength / 3);
		values = new Float32Array(n);
		for (let i = 0; i < n; i++) {
			const b = data.subarray(i * 3, i * 3 + 3);
			let v = b[0] | (b[1] << 8) | (b[2] << 16);
			if (v & 0x800000) v |= ~0xffffff;
			values[i] = v / 8388608;
		}
	} else {
		throw new Error(`${file}: unsupported format ${fmt.format}/${fmt.bits}`);
	}
	return { fmt, values };
}

const [aFile, bFile] = process.argv.slice(2);
if (!aFile || !bFile) {
	console.error('usage: node compare_wav.mjs <a.wav> <b.wav>');
	process.exit(2);
}
const a = readWav(aFile);
const b = readWav(bFile);
const info = { a: a.fmt, b: b.fmt };
let status = 0;
if (a.fmt.channels !== b.fmt.channels || a.fmt.sampleRate !== b.fmt.sampleRate || a.values.length !== b.values.length) {
	console.log(JSON.stringify({ ...info, compatible: false, framesA: a.values.length / a.fmt.channels, framesB: b.values.length / b.fmt.channels }, null, 2));
	process.exit(1);
}
let maxDiff = 0;
let maxDiffAt = -1;
let sumSqDiff = 0;
let sumSqRef = 0;
let peakRef = 0;
let peakTest = 0;
for (let i = 0; i < a.values.length; i++) {
	const va = a.values[i];
	const vb = b.values[i];
	const d = Math.abs(va - vb);
	if (d > maxDiff) {
		maxDiff = d;
		maxDiffAt = i;
	}
	sumSqDiff += d * d;
	sumSqRef += va * va;
	if (Math.abs(va) > peakRef) peakRef = Math.abs(va);
	if (Math.abs(vb) > peakTest) peakTest = Math.abs(vb);
}
const rmsDiff = Math.sqrt(sumSqDiff / a.values.length);
const rmsRef = Math.sqrt(sumSqRef / a.values.length);
const dbDiff = rmsRef > 0 ? 20 * Math.log10((rmsDiff + 1e-30) / rmsRef) : (rmsDiff > 0 ? 0 : -Infinity);
const result = {
	compatible: true,
	channels: a.fmt.channels,
	sampleRate: a.fmt.sampleRate,
	samples: a.values.length,
	peakRef,
	peakTest,
	maxAbsDiff: maxDiff,
	maxAbsDiffAtSample: maxDiffAt,
	rmsDiff,
	rmsRef,
	nullResidualDb: dbDiff
};
console.log(JSON.stringify(result, null, 2));
if (!(maxDiff <= 1e-4 || dbDiff <= -100)) status = 1;
process.exit(status);
