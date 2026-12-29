// URL options section of the Help / About dialogs of KTX2 Studio (ktx2_studio/index.html), the image API test page
// (basisu_image/index.html), the LDR video test page (video_test/index.html), and the texture test page
// (texture_test/index.html): one table, so the option text is identical across pages. Each page passes the options
// it reads, a function that names the module a set of options gives (its own selection rule), and what it loaded now
// and why.
'use strict';

// The wording follows KTX2 Studio's code comments. A value of 0 or false leaves a feature enabled.
const URL_OPTIONS_HELP = {
   nothreads: 'disables multithreading',
   nosimd: 'disables the WASM SIMD builds',
   wasm64: 'enables the WASM64 builds (opt-in on pages that default to WASM32)',
   nowasm64: 'disables the WASM64 builds',
   blobworkers: "starts the encode worker's pthreads from a blob URL, for embedded browser panes that refuse nested URL workers (some IDE/app preview panes); off by default",
   nowebgl: 'simulates WebGL context initialization failure (for testing error handling)',
   debugmodule: 'loads the Debug build of the module from build_debug/ (the module badge then shows DEBUG)',
};

// The page URL with exactly these options set (other query parameters kept; every option in URL_OPTIONS_HELP removed first).
function urlWithOptions(names)
{
   const u = new URL(window.location.href);
   for (const k of Object.keys(URL_OPTIONS_HELP)) u.searchParams.delete(k);
   const rest = u.searchParams.toString();
   u.search = [rest, ...names].filter((s) => s).join('&');
   return u.toString();
}

// Fills container. cfg: { options: [names], combos: [[names], ...], pick: async (names) => module file name, loaded: module file name,
// why: text }. pick() mirrors the page's own selection for this browser (feature detection included); a module that fails to load falls back
// to the next one, so the actual module can differ (shown as "Loaded now").
async function fillUrlOptionsHelp(container, cfg)
{
   container.textContent = '';
   const el = (tag, text) => { const e = document.createElement(tag); if (text !== undefined) e.textContent = text; return e; };
   const p = el('p');
   p.append(el('b', 'URL options'), ' (for development; add them to the page URL, e.g. index.html?nosimd or index.html?nowasm64&nosimd; a value of 0 or false leaves the feature enabled). With this browser:');
   container.appendChild(p);
   const ul = el('ul');
   ul.style.marginTop = '0';
   const row = async (names, desc) =>
   {
      const li = el('li');
      const a = el('a', names.length ? '?' + names.join('&') : '(no options)');
      a.href = urlWithOptions(names);
      li.append(a);
      if (desc) li.append(': ' + desc);
      li.append(' → ', el('code', await cfg.pick(names)));
      ul.appendChild(li);
   };
   await row([], '');
   for (const n of cfg.options) await row([n], URL_OPTIONS_HELP[n]);
   for (const c of (cfg.combos || [])) await row(c, '');
   container.appendChild(ul);
   const now = el('p');
   now.append(el('b', 'Loaded now: '), el('code', cfg.loaded || '(none yet)'), cfg.why ? ' (' + cfg.why + ')' : '');
   container.appendChild(now);
}

// The browser's WASM features (wasm-feature-detect), for the pages' pick() functions.
async function detectWasmFeatures()
{
   const fd = window.wasmFeatureDetect;
   return { threads: !!fd && await fd.threads(), simd: !!fd && await fd.simd(), memory64: !!fd && await fd.memory64(), coi: self.crossOriginIsolated === true };
}
