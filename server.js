import express from 'express';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);

const app = express();
const PORT = Number(process.env.PORT) || 3000;
const HOST = '0.0.0.0';
const indexPath = path.join(__dirname, 'index.html');

const modArchivePath = path.join(__dirname, 'dual-os-switch-1.2.0.tar.gz');

app.disable('x-powered-by');

app.get('/health', (_req, res) => {
  res.status(200).json({ ok: true });
});

app.get('/download/dual-os-switch-1.2.0.tar.gz', (_req, res) => {
  res.download(modArchivePath, 'dual-os-switch-1.2.0.tar.gz', (err) => {
    if (err && !res.headersSent) {
      res.status(404).json({ error: 'Archive not found' });
    }
  });
});

app.use('/screenshots', express.static(path.join(__dirname, 'public', 'screenshots')));

app.get(['/', '/index.html'], (_req, res) => {
  res.sendFile(indexPath);
});

app.use((_req, res) => {
  res.status(404).sendFile(indexPath);
});

app.listen(PORT, HOST, () => {
  console.log(`Serving DualBoot Engine Prime4 guide on http://${HOST}:${PORT}`);
});
