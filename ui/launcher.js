'use strict';

const path = require('node:path');
const fs = require('node:fs');
const { spawn } = require('node:child_process');

function edgeCandidates() {
  return [
    process.env.EAPO_STUDIO_EDGE,
    process.env.EDGE_PATH,
    process.env['ProgramFiles(x86)'] && path.join(process.env['ProgramFiles(x86)'], 'Microsoft', 'Edge', 'Application', 'msedge.exe'),
    process.env.ProgramFiles && path.join(process.env.ProgramFiles, 'Microsoft', 'Edge', 'Application', 'msedge.exe'),
    process.env.LOCALAPPDATA && path.join(process.env.LOCALAPPDATA, 'Microsoft', 'Edge', 'Application', 'msedge.exe')
  ].filter(Boolean);
}

function findEdge() {
  const executable = edgeCandidates().find((candidate) => fs.existsSync(candidate));
  if (!executable) throw new Error('Microsoft Edge was not found. Set EDGE_PATH to msedge.exe.');
  return executable;
}

async function launchEdge(port) {
  const executable = findEdge();
  const profile = path.join(__dirname, 'data', 'edge-profile');
  return spawn(executable, [
    `--app=http://127.0.0.1:${port}`,
    `--user-data-dir=${profile}`,
    '--no-first-run'
  ], { stdio: 'ignore', windowsHide: false });
}

async function main() {
  const { startServer, parseArguments } = require('./server.js');
  const options = parseArguments(process.argv.slice(2));
  if (options.help) {
    console.log('Usage: node launcher.js [--port <n>] [--config <path>]');
    return;
  }
  const server = await startServer({ ...options, open: false });
  console.log(`Equalizer APO Studio: http://127.0.0.1:${server.studio.port}`);
  console.log(`Target configuration: ${server.studio.targetPath}`);
  let child;
  try {
    child = await launchEdge(server.studio.port);
  } catch (error) {
    await server.studio.close();
    throw error;
  }
  child.once('error', (error) => {
    console.error(`Edge: ${error.message}`);
    server.studio.close().finally(() => { process.exitCode = 1; });
  });
  child.once('exit', () => {
    server.studio.close().finally(() => process.exit(0));
  });
  for (const signal of ['SIGINT', 'SIGTERM']) {
    process.once(signal, () => {
      child.kill();
      server.studio.close().finally(() => process.exit(0));
    });
  }
}

if (require.main === module) {
  main().catch((error) => {
    console.error(error.message);
    process.exitCode = 1;
  });
}

module.exports = { launchEdge, findEdge, edgeCandidates };
