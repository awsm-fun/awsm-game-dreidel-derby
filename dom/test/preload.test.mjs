// index.html preloads every module runtime/main.js imports, so the browser
// fetches them at once instead of one level of imports after another
// (2026-12-07: the round trips added up on a phone). This keeps the list in
// step with the imports: a module imported but not preloaded still works, only
// later, so nothing else would notice.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { dirname, join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';

const dom = join(dirname(fileURLToPath(import.meta.url)), '..');

// The module specifiers a module's source loads statically: `import … from
// '…'`, `import '…'` (side effect only), `export … from '…'`. Dynamic
// `import()` loads later on purpose: not here. A statement's bindings may
// span lines, never a quote or a semicolon, so one statement's match cannot
// run on into the next.
export function specifiers(source) {
  const found = [];
  for (const match of source.matchAll(/^[ \t]*(?:import|export)\s+(?:[^'";]*?\sfrom\s*)?['"]([^'"]+)['"]/gm)) {
    found.push(match[1]);
  }
  return found;
}

// The static imports of a module, as paths relative to dom/.
function staticImports(file) {
  const source = readFileSync(join(dom, file), 'utf8');
  return specifiers(source).map((spec) => relative(dom, join(dom, dirname(file), spec)));
}

function closure(entry) {
  const seen = new Set();
  const visit = (file) => {
    for (const next of staticImports(file)) {
      if (seen.has(next)) continue;
      seen.add(next);
      visit(next);
    }
  };
  visit(entry);
  return seen;
}

const html = readFileSync(join(dom, 'index.html'), 'utf8');
const preloaded = new Set([...html.matchAll(/<link rel="modulepreload" href="([^"]+)"/g)].map((m) => m[1]));

test('the import scan: side-effect imports, re-exports, bindings over lines; not dynamic ones', () => {
  const source = [
    "import './side.js';",
    "import { a,",
    "  b } from './ab.js';",
    "import * as all from \"./all.js\";",
    "export { c } from './c.js';",
    "export * from './star.js';",
    "export const name = 'not a module';",
    "const later = import('./later.js');",
    "import def, { d } from './d.js'",
  ].join('\n');
  assert.deepEqual(specifiers(source), ['./side.js', './ab.js', './all.js', './c.js', './star.js', './d.js']);
});

test('every module main.js imports is preloaded', () => {
  const needed = closure('runtime/main.js');
  assert.ok(needed.size > 5, 'the import scan found the modules');
  const missing = [...needed].filter((file) => !preloaded.has(file));
  assert.deepEqual(missing, [], 'add these to index.html as <link rel="modulepreload">');
});

test('every preload is a module main.js imports, and exists', () => {
  const needed = closure('runtime/main.js');
  for (const file of preloaded) {
    assert.ok(existsSync(join(dom, file)), `${file} does not exist`);
    assert.ok(needed.has(file), `${file} is preloaded but nothing imports it`);
  }
});

test('the preloaded font is the one the stylesheet uses', () => {
  const font = /<link rel="preload" href="([^"]+)" as="font"/.exec(html)?.[1];
  assert.ok(font && existsSync(join(dom, font)), 'the preloaded font exists');
  const css = readFileSync(join(dom, 'game/hud.css'), 'utf8');
  assert.ok(css.includes(`url('../${font}')`), `game/hud.css loads ${font}`);
});
