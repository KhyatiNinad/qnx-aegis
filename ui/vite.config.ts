import { defineConfig, type Plugin } from 'vite';
import react from '@vitejs/plugin-react';
import net from 'node:net';

function qnxScenarioRelay(): Plugin {
  return {
    name: 'qnx-scenario-relay',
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
          const sock = net.createConnection({ host: '127.0.0.1', port: 9091 });
          let settled = false;
          sock.setTimeout(350);
          sock.on('connect', () => {
            sock.write(`${scenario}\n`, () => {
              if (!settled) {
                settled = true;
                res.setHeader('Content-Type', 'application/json');
                res.end(JSON.stringify({ ok: true, relayed: true, scenario }));
              }
              sock.end();
            });
          });
          const fallback = () => {
            if (!settled) {
              settled = true;
              res.setHeader('Content-Type', 'application/json');
              res.end(JSON.stringify({ ok: true, relayed: false, scenario }));
            }
          };
          sock.on('timeout', () => {
            sock.destroy();
            fallback();
          });
          sock.on('error', () => {
            fallback();
          });
        });
      });
    },
  };
}

export default defineConfig({
  plugins: [react(), qnxScenarioRelay()],
  server: {
    port: 5173,
    host: '127.0.0.1',
  },
});
