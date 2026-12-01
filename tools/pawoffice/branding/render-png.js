// Renders branding/*.svg to the PNGs LibreOffice and the App Store want (Chromium through Playwright):
//   node render-png.js            -> intro.png (644x199), intro-highres.png (990x254), pawoffice-icon.png (512x512)
// pawoffice-icon.png then goes through tools/armithlon/appstore/make-icon-header.py to icon_pawoffice.h.
const { chromium } = require('playwright');
const fs = require('fs');
const path = require('path');
const jobs = [['intro.svg', 'intro.png', 644, 199], ['intro-highres.svg', 'intro-highres.png', 990, 254],
              ['pawoffice-icon.svg', 'pawoffice-icon.png', 512, 512]];
(async () => {
  const b = await chromium.launch(); const p = await b.newPage();
  for (const [svg, png, w, h] of jobs) {
    await p.setViewportSize({ width: w, height: h });
    const src = fs.readFileSync(path.join(__dirname, svg), 'utf8').replace(/<\?xml[^>]*>/, '');
    await p.setContent(`<html><body style="margin:0;background:transparent">${src}</body></html>`);
    await p.screenshot({ path: path.join(__dirname, png), omitBackground: true, clip: { x: 0, y: 0, width: w, height: h } });
  }
  await b.close();
})();
