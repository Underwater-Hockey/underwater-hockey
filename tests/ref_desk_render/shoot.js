const { chromium } = require('playwright');
const fs = require('fs');
(async () => {
  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 1278, height: 590 } });
  for (const f of fs.readdirSync('out').filter(n => n.endsWith('.svg')).sort()) {
    const svg = fs.readFileSync('out/' + f, 'utf8').replace("width='2556' height='1179'", "width='1278' height='590'");
    await page.setContent(`<html><body style="margin:0;background:#000">${svg}</body></html>`);
    await page.screenshot({ path: 'shots/' + f.replace('.svg', '.png') });
  }
  await browser.close();
})();
