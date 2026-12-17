import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const benchDir = path.join(root, 'test', 'bench');
const outDir = path.join(root, 'build', 'bench-out');
fs.mkdirSync(outDir, { recursive: true });

const args = process.argv.slice(2);
function getArg(name, def = null) {
	const i = args.indexOf(name);
	return i >= 0 && i + 1 < args.length ? args[i + 1] : def;
}
const baseline = path.resolve(getArg('--baseline', path.join(root, 'build', 'baseline', 'Benchmark.exe')));
const optimized = path.resolve(getArg('--optimized', path.join(root, 'build', 'optimized', 'Benchmark.exe')));
const repeats = Number(getArg('--repeats', '5'));
const resultPath = path.resolve(getArg('--out', path.join(root, 'docs', 'measurements.json')));
const quick = args.includes('--quick');

function cfg(name) {
	return path.join(benchDir, name);
}

const timingCases = [
	{ name: 'default_install_480', extra: [], args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'pk10_stereo_480', config: 'eq_pk10_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'pk100_stereo_480', config: 'eq_pk100_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'pk1000_stereo_480', config: 'eq_pk1000_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'graphic64_stereo_480', config: 'eq_graphic64.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'mix_all_stereo_480', config: 'mix_all_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'conv_short_stereo_480', config: 'conv_short_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'conv_3s_stereo_480', config: 'conv_3s_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'conv_5s_stereo_480', config: 'conv_5s_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'conv_3s_stereo_960', config: 'conv_3s_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '960'] },
	{ name: 'conv_5s_stereo_960', config: 'conv_5s_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '960'] },
	{ name: 'conv_3s_8ch_480', config: 'conv_3s_8ch.txt', args: ['-l', '20', '-r', '48000', '-c', '8', '--batchsize', '480'] },
	{ name: 'pk10_8ch_480', config: 'eq_pk10_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '8', '--batchsize', '480'] },
	{ name: 'iir_stereo_480', config: 'eq_iir_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '2', '--batchsize', '480'] },
	{ name: 'iir_8ch_480', config: 'eq_iir_stereo.txt', args: ['-l', '20', '-r', '48000', '-c', '8', '--batchsize', '480'] }
].filter((c) => !quick || !['pk1000_stereo_480', 'iir_8ch_480'].includes(c.name));

const nullCases = [
	{ name: 'pk10_noise', config: 'eq_pk10_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480' },
	{ name: 'pk100_noise', config: 'eq_pk100_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480' },
	{ name: 'pk1000_noise', config: 'eq_pk1000_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480' },
	{ name: 'graphic64_noise', config: 'eq_graphic64.txt', input: 'noise_stereo_2s.wav', batch: '480' },
	{ name: 'mix_all_noise', config: 'mix_all_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480' },
	{ name: 'conv_short_impulse', config: 'conv_short_stereo.txt', input: 'impulse_stereo_2s.wav', batch: '480' },
	{ name: 'conv_short_noise', config: 'conv_short_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480' },
	{ name: 'conv_3s_impulse', config: 'conv_3s_stereo.txt', input: 'impulse_stereo_2s.wav', batch: '480' },
	{ name: 'conv_3s_noise', config: 'conv_3s_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480' },
	{ name: 'conv_5s_noise', config: 'conv_5s_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480' },
	{ name: 'conv_3s_8ch_noise', config: 'conv_3s_8ch.txt', input: 'noise_8ch_2s.wav', batch: '480' },
	{ name: 'pk10_noise_960', config: 'eq_pk10_stereo.txt', input: 'noise_stereo_2s.wav', batch: '960' },
	{ name: 'conv_3s_noise_960', config: 'conv_3s_stereo.txt', input: 'noise_stereo_2s.wav', batch: '960' },
	{ name: 'pk10_8ch_noise', config: 'eq_pk10_stereo.txt', input: 'noise_8ch_2s.wav', batch: '480' },
	{ name: 'pk100_8ch_noise', config: 'eq_pk100_stereo.txt', input: 'noise_8ch_2s.wav', batch: '480' },
	{ name: 'iir_stereo_noise', config: 'eq_iir_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480' },
	{ name: 'iir_8ch_noise', config: 'eq_iir_stereo.txt', input: 'noise_8ch_2s.wav', batch: '480' }
];

const dispatchCases = [
	{ name: 'pk10_dispatch', config: 'eq_pk10_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480', levels: ['scalar', 'sse2', 'avx2', 'avx512'] },
	{ name: 'iir_dispatch', config: 'eq_iir_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480', levels: ['scalar', 'sse2', 'avx2', 'avx512'] },
	{ name: 'conv3s_dispatch', config: 'conv_3s_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480', levels: ['scalar', 'sse2', 'avx2', 'avx512'] },
	{ name: 'loudness_dispatch', config: 'eq_loudness_stereo.txt', input: 'noise_stereo_2s.wav', batch: '480', levels: ['scalar', 'sse2', 'avx2', 'avx512'] }
];

function runOne(exe, caseDef, outputPath) {
	const configArgs = caseDef.config ? ['--config', cfg(caseDef.config)] : [];
	const fullArgs = [...configArgs, ...caseDef.args, '--nopause', '-o', outputPath];
	const start = Date.now();
	const res = spawnSync(exe, fullArgs, {
		cwd: root,
		encoding: 'utf8',
		windowsHide: true,
		timeout: 180000,
		maxBuffer: 16 * 1024 * 1024
	});
	const wallMs = Date.now() - start;
	const stdout = res.stdout || '';
	const stderr = res.stderr || '';
	if (res.error) throw res.error;
	if (res.status !== 0) {
		throw new Error(`${exe} ${fullArgs.join(' ')} exited ${res.status}\n${stdout}\n${stderr}`);
	}
	const cpu = Number((stdout.match(/equivalent to\s+([0-9.eE+-]+)% CPU load/i) || [])[1]);
	const elapsed = Number((stdout.match(/samples processed in\s+([0-9.eE+-]+)\s+seconds/i) || [])[1]);
	const loadMs = Number((stdout.match(/Loading configuration took\s+([0-9.eE+-]+)\s+ms/i) || [])[1]);
	const maxOutText = ((stdout.match(/Max output level:\s*([^\s(]+)/i) || [])[1] || '').toLowerCase();
	const maxOut = maxOutText === 'inf' || maxOutText === '+inf'
		? Infinity
		: maxOutText === '-inf' ? -Infinity : maxOutText === 'nan' ? NaN : Number(maxOutText);
	const clipped = Number((stdout.match(/\((\d+) samples clipped!\)/i) || [])[1] || 0);
	if (!Number.isFinite(cpu) || !Number.isFinite(elapsed)) {
		throw new Error(`Unable to parse Benchmark output for ${caseDef.name}:\n${stdout}\n${stderr}`);
	}
	return { cpu, elapsed, loadMs, maxOut, clipped, wallMs };
}

function median(values) {
	const s = [...values].sort((a, b) => a - b);
	const m = Math.floor(s.length / 2);
	return s.length % 2 ? s[m] : (s[m - 1] + s[m]) / 2;
}

function runNull(exe, caseDef, tag, env = process.env) {
	const out = path.join(outDir, `null_${caseDef.name}_${tag}.wav`);
	const fullArgs = [
		'--config', cfg(caseDef.config),
		'-i', cfg(caseDef.input),
		'--batchsize', caseDef.batch,
		'--float-output',
		'--nopause',
		'-o', out
	];
	const res = spawnSync(exe, fullArgs, { cwd: root, env, encoding: 'utf8', windowsHide: true, timeout: 180000, maxBuffer: 16 * 1024 * 1024 });
	if (res.status !== 0) throw new Error(`${exe} null-run failed (${caseDef.name}): ${res.stdout}\n${res.stderr}`);
	return out;
}

function compareWav(a, b) {
	const r = spawnSync(process.execPath, [path.join(root, 'tools', 'compare_wav.mjs'), a, b], { encoding: 'utf8' });
	let parsed = null;
	try { parsed = JSON.parse(r.stdout); } catch { /* ignore */ }
	return { exitCode: r.status, result: parsed, stdout: r.stdout, stderr: r.stderr };
}

const report = {
	generatedAt: new Date().toISOString(),
	baseline,
	optimized,
	repeats,
	timing: [],
	nullTests: [],
	dispatchTests: []
};

const tempOut = path.join(outDir, 'timing-temp.wav');
for (const c of timingCases) {
	const baseRuns = [];
	const optRuns = [];
	for (let i = 0; i < repeats; i++) {
		const order = i % 2 === 0 ? ['base', 'opt'] : ['opt', 'base'];
		for (const which of order) {
			const r = which === 'base' ? runOne(baseline, c, tempOut) : runOne(optimized, c, tempOut);
			(which === 'base' ? baseRuns : optRuns).push(r);
		}
	}
	const baseCpu = baseRuns.map((r) => r.cpu);
	const optCpu = optRuns.map((r) => r.cpu);
	const row = {
		name: c.name,
		baselineCpuPct: median(baseCpu),
		optimizedCpuPct: median(optCpu),
		speedup: median(baseCpu) / Math.max(median(optCpu), 1e-9),
		baselineElapsedMs: median(baseRuns.map((r) => r.elapsed * 1000)),
		optimizedElapsedMs: median(optRuns.map((r) => r.elapsed * 1000)),
		baselineLoadMs: median(baseRuns.map((r) => r.loadMs)),
		optimizedLoadMs: median(optRuns.map((r) => r.loadMs)),
		baselineMaxOut: median(baseRuns.map((r) => r.maxOut)),
		optimizedMaxOut: median(optRuns.map((r) => r.maxOut)),
		baselineClipped: Math.max(...baseRuns.map((r) => r.clipped)),
		optimizedClipped: Math.max(...optRuns.map((r) => r.clipped)),
		baselineRawCpu: baseRuns.map((r) => r.cpu),
		optimizedRawCpu: optRuns.map((r) => r.cpu)
	};
	report.timing.push(row);
	console.log(`${row.name.padEnd(26)} base ${row.baselineCpuPct.toFixed(3)}%  opt ${row.optimizedCpuPct.toFixed(3)}%  speedup ${row.speedup.toFixed(2)}x`);
}

console.log('\n=== float null tests ===');
for (const c of nullCases) {
	const baseOut = runNull(baseline, c, 'base');
	const optOut = runNull(optimized, c, 'opt');
	const cmp = compareWav(baseOut, optOut);
	const bitExact = cmp.result?.rmsDiff === 0;
	const residualText = bitExact ? '-inf dB (bit-exact)' : `${cmp.result?.nullResidualDb ?? 'n/a'} dB`;
	const row = {
		name: c.name,
		config: c.config,
		input: c.input,
		batch: c.batch,
		pass: cmp.exitCode === 0,
		bitExact,
		comparison: cmp.result,
		stderr: cmp.stderr.trim()
	};
	report.nullTests.push(row);
	console.log(`${row.name.padEnd(26)} ${row.pass ? 'PASS' : 'FAIL'}  maxAbs=${cmp.result?.maxAbsDiff ?? 'n/a'}  residual=${residualText}`);
}

console.log('\n=== forced ISA dispatch consistency (optimized build, scalar reference) ===');
for (const c of dispatchCases) {
	const reference = runNull(optimized, c, 'ref_scalar', { ...process.env, EAPO_SIMD_LEVEL: 'scalar' });
	for (const level of c.levels) {
		if (level === 'scalar') continue;
		const out = runNull(optimized, c, level, { ...process.env, EAPO_SIMD_LEVEL: level });
		const cmp = compareWav(reference, out);
		const row = {
			name: c.name,
			level,
			pass: cmp.exitCode === 0,
			comparison: cmp.result
		};
		report.dispatchTests.push(row);
		console.log(`${row.name.padEnd(20)} ${level.padEnd(7)} ${row.pass ? 'PASS' : 'FAIL'}  maxAbs=${cmp.result?.maxAbsDiff ?? 'n/a'}`);
	}
}

try { fs.unlinkSync(tempOut); } catch { /* ignore */ }
fs.mkdirSync(path.dirname(resultPath), { recursive: true });
fs.writeFileSync(resultPath, JSON.stringify(report, null, 2));

const md = [];
md.push(`# EqualizerAPO SIMD benchmark report`);
md.push('');
md.push(`Generated: ${report.generatedAt}`);
md.push(`Baseline: \`${baseline}\``);
md.push(`Optimized: \`${optimized}\``);
md.push(`Repeats: ${repeats} (median CPU load shown, one core equivalent)`);
md.push('');
md.push('| Case | Baseline CPU % | Optimized CPU % | Speedup | Baseline load ms | Optimized load ms | Max output diff |');
md.push('|---|---:|---:|---:|---:|---:|---:|');
for (const r of report.timing) {
	const a = r.baselineMaxOut;
	const b = r.optimizedMaxOut;
	let maxDiff;
	if (Number.isFinite(a) && Number.isFinite(b)) maxDiff = Math.abs(a - b).toExponential(2);
	else if (Object.is(a, b)) maxDiff = '0.00e+0 (identical non-finite)';
	else maxDiff = `${a} vs ${b}`;
	md.push(`| ${r.name} | ${r.baselineCpuPct.toFixed(3)} | ${r.optimizedCpuPct.toFixed(3)} | ${r.speedup.toFixed(2)}x | ${r.baselineLoadMs.toFixed(2)} | ${r.optimizedLoadMs.toFixed(2)} | ${maxDiff} |`);
}
md.push('');
md.push('## Forced-ISA dispatch consistency (vs scalar path of optimized build)');
md.push('');
md.push('| Case | Level | Pass | Max abs diff | Null residual dB |');
md.push('|---|---|---|---:|---:|');
for (const r of report.dispatchTests) {
	const exact = r.comparison?.rmsDiff === 0;
	md.push(`| ${r.name} | ${r.level} | ${r.pass ? 'PASS' : 'FAIL'} | ${r.comparison?.maxAbsDiff ?? 'n/a'} | ${exact ? '-inf (bit-exact)' : (r.comparison?.nullResidualDb ?? 'n/a')} |`);
}
md.push('');
md.push('## Float null tests');
md.push('');
md.push('| Case | Input | Batch | Pass | Max abs diff | Null residual dB |');
md.push('|---|---|---:|---|---:|---:|');
for (const r of report.nullTests) {
	md.push(`| ${r.name} | ${r.input} | ${r.batch} | ${r.pass ? 'PASS' : 'FAIL'} | ${r.comparison?.maxAbsDiff ?? 'n/a'} | ${r.bitExact ? '-inf (bit-exact)' : (r.comparison?.nullResidualDb ?? 'n/a')} |`);
}
fs.writeFileSync(resultPath.replace(/\.json$/, '.md'), md.join('\n') + '\n');
console.log(`\nwrote ${resultPath} and ${resultPath.replace(/\.json$/, '.md')}`);
