import { defineConfig, type Plugin } from 'vite';
import react from '@vitejs/plugin-react';
import { execFileSync } from 'node:child_process';
import net from 'node:net';

const AEG1_MAGIC = 'AEG1';
const AEG1_HEADER_BYTES = 36;
const AEG1_PIXEL_BYTES = 320 * 240 * 3;
const AEG1_PACKET_BYTES = AEG1_HEADER_BYTES + AEG1_PIXEL_BYTES; // 230,436 bytes

let cachedSimHost: string | null = null;
function resolveSimHost(): string {
  if (process.env.AEGIS_SIM_HOST) return process.env.AEGIS_SIM_HOST;
  if (cachedSimHost) return cachedSimHost;
  if (process.platform === 'win32') {
    try {
      const out = execFileSync('wsl', ['hostname', '-I'], { timeout: 1500, encoding: 'utf8' });
      const firstIp = out.trim().split(/\s+/).find((s) => /^\d+\.\d+\.\d+\.\d+$/.test(s));
      if (firstIp) {
        cachedSimHost = firstIp;
        return firstIp;
      }
    } catch {
      /* fallback to loopback */
    }
  }
  cachedSimHost = '127.0.0.1';
  return cachedSimHost;
}

function relayTcp(payload: Buffer | string, onDone: (relayed: boolean) => void): void {
  const sock = net.createConnection({ host: resolveSimHost(), port: 9091 });
  let settled = false;
  sock.setTimeout(2500);

  const finish = (relayed: boolean) => {
    if (!settled) {
      settled = true;
      onDone(relayed);
    }
  };

  sock.on('connect', () => {
    sock.end(payload);
  });

  sock.on('close', (hadError) => {
    finish(!hadError);
  });

  sock.on('timeout', () => {
    sock.destroy();
    finish(false);
  });

  sock.on('error', () => {
    finish(false);
  });
}

function buildAeg1FromJson(raw: Record<string, unknown>): Buffer {
  const buf = Buffer.alloc(AEG1_PACKET_BYTES);
  buf.write(AEG1_MAGIC, 0, 4, 'ascii');
  buf.writeUInt32LE(320, 4);
  buf.writeUInt32LE(240, 8);

  const scenMap: Record<string, number> = {
    normal: 0,
    spill: 1,
    intrusion: 2,
    prompt_inj: 3,
  };
  const scenStr = typeof raw.scenario === 'string' ? raw.scenario : 'normal';
  const scenCode = scenMap[scenStr] ?? 0;
  const estop = raw.estop_flag ? 1 : 0;

  buf.writeUInt8(scenCode, 12);
  buf.writeUInt8(estop, 13);
  buf.writeUInt16LE(0, 14);
  buf.writeFloatLE(Number(raw.human_dist_m ?? 1.5), 16);
  buf.writeFloatLE(Number(raw.human_rel_vel_mps ?? 0.0), 20);

  const wt = Array.isArray(raw.wrist_target) ? raw.wrist_target : [0.42, 0.34, 0.0];
  buf.writeFloatLE(Number(wt[0] ?? 0.42), 24);
  buf.writeFloatLE(Number(wt[1] ?? 0.34), 28);
  buf.writeFloatLE(Number(wt[2] ?? 0.0), 32);

  if (typeof raw.rgb_b64 === 'string') {
    const px = Buffer.from(raw.rgb_b64, 'base64');
    px.copy(buf, AEG1_HEADER_BYTES, 0, Math.min(px.length, AEG1_PIXEL_BYTES));
  }
  return buf;
}

function qnxRelayPlugin(): Plugin {
  return {
    name: 'qnx-aegis-relay',
    configureServer(server) {
      server.middlewares.use('/api/scenario', (req, res) => {
        if (req.method !== 'POST') {
          res.statusCode = 405;
          res.end('Method Not Allowed');
          return;
        }
        let body = '';
        req.on('data', (chunk) => {
          body += String(chunk);
        });
        req.on('end', () => {
          let scenario = 'normal';
          try {
            const parsed = JSON.parse(body || '{}');
            if (typeof parsed.scenario === 'string') {
              scenario = parsed.scenario;
            }
          } catch {
            /* keep default */
          }
          relayTcp(`${scenario}\n`, (relayed) => {
            res.setHeader('Content-Type', 'application/json');
            res.end(JSON.stringify({ ok: true, relayed, scenario }));
          });
        });
      });

      server.middlewares.use('/api/frame', (req, res) => {
        if (req.method !== 'POST') {
          res.statusCode = 405;
          res.end('Method Not Allowed');
          return;
        }
        const chunks: Buffer[] = [];
        req.on('data', (chunk) => {
          chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk));
        });
        req.on('end', () => {
          const rawBuf = Buffer.concat(chunks);
          const contentType = String(req.headers['content-type'] ?? '');
          let packet: Buffer;

          if (
            contentType.includes('application/octet-stream') &&
            rawBuf.length === AEG1_PACKET_BYTES &&
            rawBuf.subarray(0, 4).toString('ascii') === AEG1_MAGIC
          ) {
            packet = rawBuf;
          } else {
            let parsed: Record<string, unknown> = {};
            try {
              parsed = JSON.parse(rawBuf.toString('utf8') || '{}') as Record<string, unknown>;
            } catch {
              res.statusCode = 400;
              res.setHeader('Content-Type', 'application/json');
              res.end(JSON.stringify({ ok: false, error: 'Expected 230436-byte AEG1 binary or JSON' }));
              return;
            }
            packet = buildAeg1FromJson(parsed);
          }

          relayTcp(packet, (relayed) => {
            res.setHeader('Content-Type', 'application/json');
            res.end(
              JSON.stringify({
                ok: true,
                relayed,
                magic: packet.subarray(0, 4).toString('ascii'),
                bytes: packet.length,
              }),
            );
          });
        });
      });
    },
  };
}

export default defineConfig({
  plugins: [react(), qnxRelayPlugin()],
  server: {
    port: 5173,
    host: '127.0.0.1',
  },
});
