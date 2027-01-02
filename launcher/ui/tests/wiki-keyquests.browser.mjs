import { createServer } from 'vite';
import { readFile } from 'node:fs/promises';

// Synthetic data only. Open the printed URL in a browser; window.wikiTestResult
// reports assertions against the real WikiPage, including clicks and navigation.
const server = await createServer({
  server: { host: '127.0.0.1', port: 5186, strictPort: true },
  plugins: [{
    name: 'wiki-keyquests-browser-test',
    configureServer(vite) {
      // Optional, explicit off-repo input for manual acceptance; never copied to the repository.
      if (process.env.WIKI_JSON_PATH) vite.middlewares.use('/wiki-acceptance-data', async (_req, res) => {
        try {
          res.setHeader('Content-Type', 'application/json');
          res.end(await readFile(process.env.WIKI_JSON_PATH, 'utf8'));
        } catch (error) { res.statusCode = 500; res.end(String(error)); }
      });
      vite.middlewares.use('/wiki-keyquests-test', async (_req, res) => {
        res.setHeader('Content-Type', 'text/html');
        res.end(await vite.transformIndexHtml('/wiki-keyquests-test', '<html><body><div id="root"></div><script type="module" src="/tests/wiki-keyquests.fixture.jsx"></script></body></html>'));
      });
    },
  }],
});
await server.listen();
console.log('Wiki component browser test: http://127.0.0.1:5186/wiki-keyquests-test');
