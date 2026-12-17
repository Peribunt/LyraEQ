'use strict';

const http = require('node:http');
const fs = require('node:fs');
const fsp = require('node:fs/promises');
const path = require('node:path');
const crypto = require('node:crypto');
const { execFile } = require('node:child_process');
const { promisify } = require('node:util');
const execFileAsync = promisify(execFile);

const HOST = '127.0.0.1';
const DEFAULT_PORT = 8765;
const FALLBACK_CONFIG = 'C:\\Program Files\\EqualizerAPO\\config\\config.txt';
const STUDIO_HEADER = '# Equalizer APO Studio';
const WRITE_DEBOUNCE_MS = 25;
const MAX_BODY = 24 * 1024 * 1024;
const STATIC_FILES = new Map([
  ['/', ['index.html', 'text/html; charset=utf-8']],
  ['/index.html', ['index.html', 'text/html; charset=utf-8']],
  ['/app.js', ['app.js', 'text/javascript; charset=utf-8']],
  ['/styles.css', ['styles.css', 'text/css; charset=utf-8']],
  ['/dsp.mjs', ['dsp.mjs', 'text/javascript; charset=utf-8']],
  ['/room-data.mjs', ['room-data.mjs', 'text/javascript; charset=utf-8']],
  ['/room-acoustics.mjs', ['room-acoustics.mjs', 'text/javascript; charset=utf-8']],
  ['/room-audio.mjs', ['room-audio.mjs', 'text/javascript; charset=utf-8']],
  ['/room-config.mjs', ['room-config.mjs', 'text/javascript; charset=utf-8']],
  ['/room-topdown.mjs', ['room-topdown.mjs', 'text/javascript; charset=utf-8']],
  ['/room-view3d.mjs', ['room-view3d.mjs', 'text/javascript; charset=utf-8']],
  ['/room-charts.mjs', ['room-charts.mjs', 'text/javascript; charset=utf-8']],
  ['/room-window.js', ['room-window.js', 'text/javascript; charset=utf-8']],
  ['/room-window.css', ['room-window.css', 'text/css; charset=utf-8']]
]);

function delay(ms) { return new Promise((resolve) => setTimeout(resolve, ms)); }

async function resolveConfigPath(explicitPath) {
  if (explicitPath) return path.resolve(explicitPath);
  if (process.platform === 'win32') {
    try {
      const { stdout } = await execFileAsync('reg.exe', [
        'query', 'HKLM\\SOFTWARE\\EqualizerAPO', '/v', 'ConfigPath'
      ], { windowsHide: true, timeout: 5000, encoding: 'utf8' });
      const match = /^\s*ConfigPath\s+REG_[A-Z_]+\s+(.+?)\s*$/im.exec(stdout);
      if (match && match[1]) return path.resolve(match[1], 'config.txt');
    } catch {
      // Equalizer APO is not installed or its registry value is unavailable.
    }
  }
  return FALLBACK_CONFIG;
}

async function pathExists(filePath) {
  try { await fsp.access(filePath); return true; } catch { return false; }
}

async function isWritable(filePath) {
  try {
    await fsp.access(filePath, fs.constants.W_OK);
    return true;
  } catch {
    // A target in a new nested directory is writable when its nearest existing
    // ancestor is; atomicWrite creates the missing directory chain.
    let directory = path.dirname(filePath);
    while (true) {
      try {
        await fsp.access(directory, fs.constants.W_OK);
        return true;
      } catch {
        const parent = path.dirname(directory);
        if (parent === directory) return false;
        directory = parent;
      }
    }
  }
}

async function atomicWrite(filePath, data) {
  await fsp.mkdir(path.dirname(filePath), { recursive: true });
  const temporary = `${filePath}.${process.pid}.${crypto.randomUUID()}.tmp`;
  const binary = Buffer.isBuffer(data) || data instanceof Uint8Array;
  let renamed = false;
  try {
    if (binary) {
      await fsp.writeFile(temporary, data, { flag: 'w' });
    } else {
      await fsp.writeFile(temporary, data, { encoding: 'utf8', flag: 'w' });
    }
    for (let attempt = 0; attempt < 6; attempt++) {
      try {
        await fsp.rename(temporary, filePath);
        renamed = true;
        break;
      } catch (error) {
        if (!['EPERM', 'EBUSY', 'EACCES'].includes(error.code) || attempt === 5) break;
        await delay(20);
      }
    }
    if (!renamed) {
      // Equalizer APO can briefly hold the destination open on Windows. A direct
      // write is the only useful fallback when an atomic replace was refused.
      if (binary) {
        await fsp.writeFile(filePath, data);
      } else {
        await fsp.writeFile(filePath, data, 'utf8');
      }
    }
  } finally {
    if (!renamed) await fsp.rm(temporary, { force: true }).catch(() => {});
  }
}

class LiveWriter {
  constructor(targetPath, statePath, state, dsp, composeConfig = null) {
    this.targetPath = targetPath;
    this.backupPath = `${targetPath}.eapo-studio-backup`;
    this.statePath = statePath;
    this.state = state;
    this.dsp = dsp;
    this.composeConfig = typeof composeConfig === 'function'
      ? composeConfig
      : (value) => dsp.generateConfig(value);
    this.lastWrite = null;
    this.error = null;
    this.pendingConfig = null;
    this.pendingState = null;
    this.configTimer = null;
    this.stateTimer = null;
    this.configWrite = null;
    this.stateWrite = null;
    this.closed = false;
  }

  updateState(state) {
    if (this.closed) throw new Error('Studio writer is closed');
    this.state = state;
    this.pendingConfig = state;
    this.pendingState = state;
    clearTimeout(this.configTimer);
    clearTimeout(this.stateTimer);
    this.configTimer = setTimeout(() => {
      this.configTimer = null;
      this.drainConfig();
    }, WRITE_DEBOUNCE_MS);
    this.stateTimer = setTimeout(() => {
      this.stateTimer = null;
      this.drainState();
    }, WRITE_DEBOUNCE_MS);
    this.configTimer.unref();
    this.stateTimer.unref();
  }

  drainConfig() {
    if (this.configWrite || this.pendingConfig === null) return;
    const config = this.composeConfig(this.pendingConfig);
    this.pendingConfig = null;
    this.configWrite = this.writeConfig(config)
      .catch((error) => { this.error = error.message || String(error); })
      .finally(() => {
        this.configWrite = null;
        if (this.pendingConfig !== null && !this.configTimer && !this.closed) {
          this.configTimer = setTimeout(() => {
            this.configTimer = null;
            this.drainConfig();
          }, WRITE_DEBOUNCE_MS);
          this.configTimer.unref();
        }
      });
  }

  drainState() {
    if (this.stateWrite || this.pendingState === null) return;
    const serialized = JSON.stringify(this.pendingState, null, 2);
    this.pendingState = null;
    this.stateWrite = atomicWrite(this.statePath, serialized)
      .catch(() => {})
      .finally(() => {
        this.stateWrite = null;
        if (this.pendingState !== null && !this.stateTimer && !this.closed) {
          this.stateTimer = setTimeout(() => {
            this.stateTimer = null;
            this.drainState();
          }, WRITE_DEBOUNCE_MS);
          this.stateTimer.unref();
        }
      });
  }

  async writeConfig(config) {
    // Never back up a file previously generated by this Studio. For an original
    // Equalizer APO configuration, COPYFILE_EXCL guarantees a one-time backup.
    let existing;
    try {
      existing = await fsp.readFile(this.targetPath, 'utf8');
    } catch (error) {
      if (error.code !== 'ENOENT') throw error;
    }
    if (existing !== undefined && !existing.startsWith(STUDIO_HEADER)) {
      await fsp.copyFile(this.targetPath, this.backupPath, fs.constants.COPYFILE_EXCL)
        .catch((error) => {
          if (error.code !== 'EEXIST') throw error;
        });
    }
    await atomicWrite(this.targetPath, config);
    this.lastWrite = new Date().toISOString();
    this.error = null;
  }

  async status() {
    return {
      targetPath: this.targetPath,
      statePath: this.statePath,
      writable: await isWritable(this.targetPath),
      lastWrite: this.lastWrite,
      error: this.error,
      pending: this.pendingConfig !== null || this.configWrite !== null,
      backupExists: await pathExists(this.backupPath)
    };
  }

  async restoreBackup() {
    if (!await pathExists(this.backupPath)) throw Object.assign(new Error('No Studio backup exists'), { statusCode: 404 });
    clearTimeout(this.configTimer);
    clearTimeout(this.stateTimer);
    this.configTimer = null;
    this.stateTimer = null;
    this.pendingConfig = null;
    this.pendingState = null;
    if (this.configWrite) await this.configWrite;
    if (this.stateWrite) await this.stateWrite;
    const original = await fsp.readFile(this.backupPath, 'utf8');
    await atomicWrite(this.targetPath, original);
    this.lastWrite = new Date().toISOString();
    this.error = null;
    this.state = this.dsp.normalizeState({});
    await atomicWrite(this.statePath, JSON.stringify(this.state, null, 2));
    return this.state;
  }

  async close() {
    if (this.closed) return;
    clearTimeout(this.configTimer);
    clearTimeout(this.stateTimer);
    this.configTimer = null;
    this.stateTimer = null;
    if (this.configWrite) await this.configWrite;
    if (this.stateWrite) await this.stateWrite;
    this.closed = true;
    this.drainConfig();
    this.drainState();
    if (this.configWrite) await this.configWrite;
    if (this.stateWrite) await this.stateWrite;
  }
}

function send(response, statusCode, body, contentType = 'application/json; charset=utf-8', method = 'GET') {
  const buffer = Buffer.isBuffer(body) ? body : Buffer.from(String(body));
  response.writeHead(statusCode, {
    'Content-Type': contentType,
    'Content-Length': buffer.length,
    'Cache-Control': 'no-store',
    'X-Content-Type-Options': 'nosniff',
    'Cross-Origin-Resource-Policy': 'same-origin'
  });
  response.end(method === 'HEAD' ? undefined : buffer);
}

function sendJson(response, statusCode, value, method = 'GET') {
  send(response, statusCode, JSON.stringify(value), 'application/json; charset=utf-8', method);
}

function readJson(request) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    let length = 0;
    request.on('data', (chunk) => {
      length += chunk.length;
      if (length > MAX_BODY) {
        reject(Object.assign(new Error('Request body is too large'), { statusCode: 413 }));
        request.destroy();
        return;
      }
      chunks.push(chunk);
    });
    request.on('end', () => {
      try {
        const text = Buffer.concat(chunks).toString('utf8');
        resolve(text ? JSON.parse(text) : {});
      } catch {
        reject(Object.assign(new Error('Invalid JSON request body'), { statusCode: 400 }));
      }
    });
    request.on('error', reject);
  });
}

async function loadState(statePath, dsp) {
  try {
    return { state: dsp.normalizeState(JSON.parse(await fsp.readFile(statePath, 'utf8'))), existed: true };
  } catch (error) {
    if (error.code === 'ENOENT') return { state: dsp.normalizeState({}), existed: false };
    throw error;
  }
}

let roomDataModule = null;
let roomConfigModule = null;
let roomAudioModule = null;
const ROOM_BRIR_SAMPLE_RATES = Object.freeze([44100, 48000, 96000, 192000]);

async function loadRoomData() {
  if (!roomDataModule) roomDataModule = await import('./room-data.mjs');
  return roomDataModule;
}

async function loadRoomConfig() {
  if (!roomConfigModule) roomConfigModule = await import('./room-config.mjs');
  return roomConfigModule;
}

async function loadRoomAudio() {
  if (!roomAudioModule) roomAudioModule = await import('./room-audio.mjs');
  return roomAudioModule;
}

async function loadRoomStateFile(roomStatePath) {
  const roomData = await loadRoomData();
  try {
    return roomData.normalizeRoomState(JSON.parse(await fsp.readFile(roomStatePath, 'utf8')));
  } catch {
    return roomData.normalizeRoomState({});
  }
}

async function loadRoomAppliedFile(roomAppliedPath) {
  try {
    const parsed = JSON.parse(await fsp.readFile(roomAppliedPath, 'utf8'));
    return Boolean(parsed && parsed.applied === true);
  } catch {
    return false;
  }
}

async function startServer(options = {}) {
  const dsp = await import('./dsp.mjs');
  const targetPath = await resolveConfigPath(options.configPath);
  const statePath = path.resolve(options.statePath || path.join(__dirname, 'data', 'state.json'));
  const roomStatePath = path.resolve(options.roomStatePath || path.join(__dirname, 'data', 'room-state.json'));
  const roomAppliedPath = path.resolve(
    options.roomAppliedPath || path.join(path.dirname(roomStatePath), 'room-applied.json')
  );
  // Equalizer APO runs in audiodg (LocalService), which cannot read user-profile
  // paths by default. BRIR WAV files must live beside the active config file
  // (or another LocalService-readable location) and be referenced relatively.
  const targetDirectory = path.dirname(targetPath);
  const roomBrirBasePath = path.resolve(
    options.roomBrirBasePath || path.join(targetDirectory, 'room-brir')
  );
  let roomLastWrite = null;
  let roomError = null;
  const roomStatus = () => ({ statePath: roomStatePath, lastWrite: roomLastWrite, error: roomError });
  const roomData = await loadRoomData();
  const roomConfig = await loadRoomConfig();
  let currentRoom = await loadRoomStateFile(roomStatePath);
  let roomApplied = await loadRoomAppliedFile(roomAppliedPath);
  let brirCache = null;

  const ensureRoomBrirs = async (roomValue) => {
    const key = JSON.stringify(roomValue);
    if (brirCache && brirCache.roomKey === key) return brirCache.files;
    const roomAudio = await loadRoomAudio();
    const files = {};
    const writes = [];
    for (const rate of ROOM_BRIR_SAMPLE_RATES) {
      const response = roomAudio.synthesizeRoomSpeakerResponses(roomValue, {
        sampleRate: rate,
        normalization: 'response'
      });
      const channels = [];
      for (const speaker of response.speakers) {
        channels.push(speaker.left, speaker.right);
      }
      const bytes = roomAudio.encodeFloat32Wav(channels, rate);
      const filePath = `${roomBrirBasePath}-${rate}.wav`;
      files[rate] = filePath;
      writes.push(atomicWrite(filePath, Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength)));
    }
    await Promise.all(writes);
    brirCache = { roomKey: key, files };
    return files;
  };

  const configBrirFiles = (files) => {
    const mapped = {};
    for (const [rate, filePath] of Object.entries(files)) {
      const resolved = path.resolve(filePath);
      const sameDirectory = path.dirname(resolved).toLowerCase() === path.resolve(targetDirectory).toLowerCase();
      mapped[rate] = sameDirectory ? path.basename(resolved) : resolved;
    }
    return mapped;
  };

  if (roomApplied) {
    try {
      await ensureRoomBrirs(currentRoom);
    } catch (error) {
      roomError = error.message || String(error);
    }
  }

  const composeConfig = (state) => {
    const base = dsp.generateConfig(state);
    if (!roomApplied || (state && state.bypass)) return base;
    if (!brirCache || brirCache.roomKey !== JSON.stringify(currentRoom)) return base;
    let snippet;
    try {
      snippet = roomConfig.generateRoomBrirApoConfig(currentRoom, configBrirFiles(brirCache.files));
    } catch {
      return base;
    }
    const block = String(snippet || '').replace(/\r\n/g, '\n').replace(/\n/g, '\r\n');
    if (!block) return base;
    const header = '# Room simulation circuit (Room Simulator applied to Equalizer APO devices)\r\n';
    return `${base}${header}${block}${block.endsWith('\r\n') ? '' : '\r\n'}`;
  };
  const loaded = await loadState(statePath, dsp);
  const writer = new LiveWriter(targetPath, statePath, loaded.state, dsp, composeConfig);
  if (loaded.existed && options.syncOnStart !== false) writer.updateState(loaded.state);

  const server = http.createServer(async (request, response) => {
    const method = request.method || 'GET';
    let url;
    try {
      url = new URL(request.url, `http://${HOST}`);
    } catch {
      sendJson(response, 400, { error: 'Malformed URL' }, method);
      return;
    }
    try {
      if (url.pathname === '/api/state') {
        if (method === 'GET' || method === 'HEAD') {
          sendJson(response, 200, { state: writer.state, status: await writer.status() }, method);
        } else if (method === 'PUT') {
          const state = dsp.normalizeState(await readJson(request));
          writer.updateState(state);
          sendJson(response, 202, { state: writer.state, status: await writer.status() });
        } else {
          sendJson(response, 405, { error: 'Method not allowed' }, method);
        }
        return;
      }
      if (url.pathname === '/api/reset' && method === 'POST') {
        const state = dsp.normalizeState({});
        writer.updateState(state);
        sendJson(response, 202, { state: writer.state, status: await writer.status() });
        return;
      }
      if (url.pathname === '/api/restore-backup' && method === 'POST') {
        const state = await writer.restoreBackup();
        if (roomApplied) {
          roomApplied = false;
          try {
            await atomicWrite(roomAppliedPath, JSON.stringify({ applied: false }, null, 2));
            roomError = null;
          } catch (error) {
            roomError = error.message || String(error);
          }
        }
        sendJson(response, 200, { state, applied: roomApplied, status: await writer.status() });
        return;
      }
      if (url.pathname === '/api/config' && (method === 'GET' || method === 'HEAD')) {
        send(response, 200, composeConfig(writer.state), 'text/plain; charset=utf-8', method);
        return;
      }
      if (url.pathname === '/api/room/snippet' && (method === 'GET' || method === 'HEAD')) {
        try {
          const files = await ensureRoomBrirs(currentRoom);
          const snippet = roomConfig.generateRoomBrirApoConfig(currentRoom, configBrirFiles(files));
          roomError = null;
          send(response, 200, snippet, 'text/plain; charset=utf-8', method);
        } catch (error) {
          roomError = error.message || String(error);
          throw error;
        }
        return;
      }
      if (url.pathname === '/api/room/apply') {
        if (method === 'GET' || method === 'HEAD') {
          sendJson(response, 200, { applied: roomApplied, status: await writer.status() }, method);
        } else if (method === 'PUT') {
          const input = await readJson(request);
          if (input === null || typeof input !== 'object' || Array.isArray(input) || typeof input.applied !== 'boolean') {
            throw Object.assign(new Error('Body must be an object with boolean "applied"'), { statusCode: 400 });
          }
          const nextApplied = input.applied;
          if (nextApplied) {
            try {
              await ensureRoomBrirs(currentRoom);
              roomError = null;
            } catch (error) {
              roomError = error.message || String(error);
              throw error;
            }
          }
          roomApplied = nextApplied;
          try {
            await atomicWrite(roomAppliedPath, JSON.stringify({ applied: roomApplied }, null, 2));
            roomError = null;
          } catch (error) {
            roomError = error.message || String(error);
            throw error;
          }
          writer.updateState(writer.state);
          sendJson(response, 200, { applied: roomApplied, status: await writer.status() });
        } else {
          sendJson(response, 405, { error: 'Method not allowed' }, method);
        }
        return;
      }
      if (url.pathname === '/api/room') {
        if (method === 'GET' || method === 'HEAD') {
          const roomDataModule = await loadRoomData();
          let room;
          try {
            room = roomDataModule.normalizeRoomState(JSON.parse(await fsp.readFile(roomStatePath, 'utf8')));
          } catch {
            room = roomDataModule.normalizeRoomState({});
          }
          currentRoom = room;
          sendJson(response, 200, { room, applied: roomApplied, status: roomStatus() }, method);
        } else if (method === 'PUT') {
          const input = await readJson(request);
          if (input === null || typeof input !== 'object' || Array.isArray(input)) {
            throw Object.assign(new Error('Room state must be a JSON object'), { statusCode: 400 });
          }
          const roomDataModule = await loadRoomData();
          const room = roomDataModule.normalizeRoomState(input);
          try {
            await atomicWrite(roomStatePath, JSON.stringify(room, null, 2));
            roomLastWrite = new Date().toISOString();
            roomError = null;
          } catch (error) {
            roomError = error.message || String(error);
            throw error;
          }
          currentRoom = room;
          if (roomApplied) {
            try {
              await ensureRoomBrirs(currentRoom);
              roomError = null;
            } catch (error) {
              roomError = error.message || String(error);
              throw error;
            }
            writer.updateState(writer.state);
          }
          sendJson(response, 200, { room, applied: roomApplied, status: roomStatus() });
        } else {
          sendJson(response, 405, { error: 'Method not allowed' }, method);
        }
        return;
      }
      const staticFile = STATIC_FILES.get(url.pathname);
      if (staticFile && (method === 'GET' || method === 'HEAD')) {
        const contents = await fsp.readFile(path.join(__dirname, staticFile[0]));
        send(response, 200, contents, staticFile[1], method);
        return;
      }
      if (url.pathname === '/favicon.ico') {
        response.writeHead(204, { 'Cache-Control': 'public, max-age=86400' });
        response.end();
        return;
      }
      sendJson(response, 404, { error: 'Not found' }, method);
    } catch (error) {
      if (!response.headersSent) {
        sendJson(response, error.statusCode || 500, { error: error.message || 'Internal server error' }, method);
      } else {
        response.end();
      }
    }
  });

  server.on('clientError', (_error, socket) => {
    if (socket.writable) socket.end('HTTP/1.1 400 Bad Request\r\n\r\n');
  });

  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(options.port ?? DEFAULT_PORT, HOST, () => {
      server.off('error', reject);
      resolve();
    });
  });

  server.studio = {
    targetPath,
    statePath,
    roomStatePath,
    roomAppliedPath,
    roomBrirBasePath,
    get port() { return server.address().port; },
    async close() {
      await writer.close();
      if (server.listening) {
        await new Promise((resolve) => {
          server.close(resolve);
          server.closeAllConnections();
        });
      }
    }
  };

  if (options.open !== false) {
    const { launchEdge } = require('./launcher.js');
    try {
      const child = await launchEdge(server.studio.port);
      child.once('exit', () => { server.studio.close().catch(() => {}); });
      child.once('error', () => { server.studio.close().catch(() => {}); });
    } catch (error) {
      writer.error = `Could not open Microsoft Edge: ${error.message}`;
      console.error(writer.error);
    }
  }
  return server;
}

function parseArguments(argv) {
  const options = { open: true, port: DEFAULT_PORT };
  for (let index = 0; index < argv.length; index++) {
    const argument = argv[index];
    if (argument === '--no-open') options.open = false;
    else if (argument === '--port' || argument === '--config' || argument === '--room-state') {
      const value = argv[++index];
      if (!value) throw new Error(`${argument} requires a value`);
      if (argument === '--port') {
        const port = Number(value);
        if (!Number.isInteger(port) || port < 1 || port > 65535) throw new Error('Invalid port');
        options.port = port;
      } else if (argument === '--config') options.configPath = value;
      else options.roomStatePath = value;
    } else if (argument === '--help' || argument === '-h') options.help = true;
    else throw new Error(`Unknown argument: ${argument}`);
  }
  return options;
}

if (require.main === module) {
  (async () => {
    const options = parseArguments(process.argv.slice(2));
    if (options.help) {
      console.log('Usage: node server.js [--port <n>] [--config <path>] [--room-state <path>] [--no-open]');
      return;
    }
    const server = await startServer(options);
    console.log(`Equalizer APO Studio: http://${HOST}:${server.studio.port}`);
    console.log(`Target configuration: ${server.studio.targetPath}`);
    for (const signal of ['SIGINT', 'SIGTERM']) {
      process.once(signal, () => {
        server.studio.close().finally(() => process.exit(0));
      });
    }
  })().catch((error) => {
    console.error(error.message);
    process.exitCode = 1;
  });
}

module.exports = { startServer, resolveConfigPath, atomicWrite, parseArguments, STUDIO_HEADER, FALLBACK_CONFIG };
