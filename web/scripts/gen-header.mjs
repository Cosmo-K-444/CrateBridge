import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const webDir = path.resolve(__dirname, '..');
const repoRoot = path.resolve(webDir, '..');
const distHtml = path.join(webDir, 'dist', 'index.html');
const outHeader = path.join(repoRoot, 'src', 'platform', 'web_companion_bundle.hpp');

if (!fs.existsSync(distHtml)) {
  console.error(`Missing built single-file bundle: ${distHtml}`);
  process.exit(1);
}

const raw = fs.readFileSync(distHtml, 'utf8').replace(/\r\n/g, '\n');
const bytes = Buffer.from(raw, 'utf8');
const rows = [];
for (let i = 0; i < bytes.length; i += 20) {
  const slice = [];
  for (let j = i; j < Math.min(i + 20, bytes.length); ++j) {
    slice.push(`0x${bytes[j].toString(16).padStart(2, '0')}`);
  }
  rows.push(`  ${slice.join(',')}`);
}

const header = [
  '#pragma once',
  '',
  '#include <cstddef>',
  '',
  '// Auto-generated from web/ via `npm run build`. Do not edit by hand.',
  'namespace cratebridge {',
  '',
  'inline constexpr unsigned char kWebCompanionHtmlBytes[] = {',
  rows.join(',\n'),
  '};',
  `inline constexpr std::size_t kWebCompanionHtmlSize = sizeof(kWebCompanionHtmlBytes);`,
  '',
  '}  // namespace cratebridge',
  '',
].join('\n');

fs.writeFileSync(outHeader, header, 'utf8');
console.log(`Wrote ${outHeader} (${bytes.length} bytes HTML)`);
