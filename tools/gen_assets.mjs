import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const benchDir = path.join(root, 'test', 'bench');
fs.mkdirSync(benchDir, { recursive: true });

function writeFloatWav(file, channels, sampleRate, frames) {
	const dataBytes = frames * channels * 4;
	const buf = Buffer.alloc(44 + dataBytes);
	buf.write('RIFF', 0);
	buf.writeUInt32LE(36 + dataBytes, 4);
	buf.write('WAVE', 8);
	buf.write('fmt ', 12);
	buf.writeUInt32LE(16, 16);
	buf.writeUInt16LE(3, 20); // IEEE float
	buf.writeUInt16LE(channels, 22);
	buf.writeUInt32LE(sampleRate, 24);
	buf.writeUInt32LE(sampleRate * channels * 4, 28);
	buf.writeUInt16LE(channels * 4, 32);
	buf.writeUInt16LE(32, 34);
	buf.write('data', 36);
	buf.writeUInt32LE(dataBytes, 40);
	return { buf, dataOffset: 44 };
}

function lcg(seed) {
	let s = seed >>> 0;
	return () => {
		s = (Math.imul(s, 1664525) + 1013904223) >>> 0;
		return s / 4294967296;
	};
}

function writeRoomIr(name, seconds, channels, t60, sampleRate = 48000) {
	const frames = Math.round(seconds * sampleRate);
	const { buf, dataOffset } = writeFloatWav(name, channels, sampleRate, frames);
	let off = dataOffset;
	for (let c = 0; c < channels; c++) {
		const rnd = lcg(0x12345678 + c * 0x9e3779b9);
		const decay = Math.log(1000) / (t60 * sampleRate);
		const fade = Math.round(0.015 * sampleRate);
		for (let n = 0; n < frames; n++) {
			let v = (rnd() * 2 - 1) * Math.exp(-decay * n) * 0.02;
			if (n < fade) v *= n / fade;
			if (n === 0) v += 0.7;
			buf.writeFloatLE(v, off);
			off += 4;
		}
	}
	fs.writeFileSync(path.join(benchDir, name), buf);
	console.log(`wrote ${name}: ${frames} frames, ${channels} ch, ${seconds}s`);
}

function writeNoise(name, seconds, channels, sampleRate = 48000) {
	const frames = Math.round(seconds * sampleRate);
	const { buf, dataOffset } = writeFloatWav(name, channels, sampleRate, frames);
	let off = dataOffset;
	for (let c = 0; c < channels; c++) {
		const rnd = lcg(0xdeadbeef + c * 0x45d9f3b);
		for (let n = 0; n < frames; n++) {
			const v = (rnd() * 2 - 1) * 0.12;
			buf.writeFloatLE(v, off);
			off += 4;
		}
	}
	fs.writeFileSync(path.join(benchDir, name), buf);
	console.log(`wrote ${name}: ${frames} frames, ${channels} ch, ${seconds}s`);
}

function writeImpulse(name, seconds, channels, sampleRate = 48000) {
	const frames = Math.round(seconds * sampleRate);
	const { buf, dataOffset } = writeFloatWav(name, channels, sampleRate, frames);
	buf.writeFloatLE(1.0, dataOffset);
	if (frames > 4800) buf.writeFloatLE(0.5, dataOffset + 4800 * channels * 4);
	fs.writeFileSync(path.join(benchDir, name), buf);
	console.log(`wrote ${name}: ${frames} frames, ${channels} ch, ${seconds}s impulse`);
}

writeRoomIr('room_3s.wav', 3.0, 2, 1.8);
writeRoomIr('room_5s.wav', 5.0, 2, 2.5);
writeRoomIr('room_3s_8ch.wav', 3.0, 8, 1.8);
writeRoomIr('room_short_0.25s.wav', 0.25, 2, 0.1);
writeNoise('noise_stereo_2s.wav', 2.0, 2);
writeNoise('noise_8ch_2s.wav', 2.0, 8);
writeImpulse('impulse_stereo_2s.wav', 2.0, 2);

function pkBands(count) {
	let lines = ['Preamp: -6 dB'];
	const freqs = [20, 31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 12000, 16000];
	for (let i = 0; i < count; i++) {
		const f = count <= freqs.length
			? freqs[i % freqs.length]
			: 20 * Math.pow(1000, count > 1 ? i / (count - 1) : 0);
		const g = ((i % 7) - 3) * 0.25;
		const q = 1.2 + (i % 5) * 0.15;
		lines.push(`Filter: ON PK Fc ${f.toFixed(2)} Hz Gain ${g.toFixed(2)} dB Q ${q.toFixed(3)}`);
	}
	return lines.join('\n') + '\n';
}

fs.writeFileSync(path.join(benchDir, 'eq_pk10_stereo.txt'), pkBands(10));
fs.writeFileSync(path.join(benchDir, 'eq_pk100_stereo.txt'), pkBands(100));
fs.writeFileSync(path.join(benchDir, 'eq_pk1000_stereo.txt'), pkBands(1000));

const graphicPoints = [];
for (let i = 0; i < 64; i++) {
	const f = 20 * Math.pow(1000, i / 63);
	const g = Math.sin(i * 0.45) * 4;
	graphicPoints.push(`${f.toFixed(3)} ${g.toFixed(2)}`);
}
fs.writeFileSync(path.join(benchDir, 'eq_graphic64.txt'), `Preamp: -6 dB\nGraphicEQ: ${graphicPoints.join('; ')}\n`);

function makeLowpassCoefficients(freq, q, sampleRate = 48000) {
	const omega = 2 * Math.PI * freq / sampleRate;
	const sn = Math.sin(omega);
	const cs = Math.cos(omega);
	const alpha = sn / (2 * q);
	const b0 = (1 - cs) / 2;
	const b1 = 1 - cs;
	const b2 = (1 - cs) / 2;
	const a0 = 1 + alpha;
	const a1 = -2 * cs;
	const a2 = 1 - alpha;
	return [b0, b1, b2, a0, a1, a2].map((v) => v.toPrecision(12));
}
const iirLines = ['Preamp: -6 dB'];
for (const [f, q] of [[250, 0.707], [1000, 0.707], [4000, 1.2]]) {
	iirLines.push(`Filter: ON IIR Order 2 Coefficients ${makeLowpassCoefficients(f, q).join(' ')}`);
}
fs.writeFileSync(path.join(benchDir, 'eq_iir_stereo.txt'), `${iirLines.join('\n')}\n`);
fs.writeFileSync(path.join(benchDir, 'eq_loudness_stereo.txt'), 'LoudnessCorrection: State 1 ReferenceLevel 80 ReferenceOffset 0 Attenuation 1\n');

fs.writeFileSync(path.join(benchDir, 'conv_3s_stereo.txt'), 'Preamp: -12 dB\nConvolution: room_3s.wav\n');
fs.writeFileSync(path.join(benchDir, 'conv_5s_stereo.txt'), 'Preamp: -12 dB\nConvolution: room_5s.wav\n');
fs.writeFileSync(path.join(benchDir, 'conv_short_stereo.txt'), 'Preamp: -12 dB\nConvolution: room_short_0.25s.wav\n');
fs.writeFileSync(path.join(benchDir, 'conv_3s_8ch.txt'), 'Preamp: -12 dB\nConvolution: room_3s_8ch.wav\n');
fs.writeFileSync(
	path.join(benchDir, 'mix_all_stereo.txt'),
	[
		'Preamp: -8 dB',
		...pkBands(8).split('\n').slice(1),
		'Copy: L_REV=L R_REV=R',
		'Channel: L_REV R_REV',
		'Convolution: room_short_0.25s.wav',
		'Channel: L R',
		'Delay: 5 ms',
		'Copy: L=0.85*L+0.15*L_REV R=0.85*R+0.15*R_REV',
		''
	].join('\n')
);
console.log('wrote benchmark configs');
