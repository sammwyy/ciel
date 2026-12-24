#!/usr/bin/env node
/**
 * Render Ciel's custom 66-icon "Cyber-Angel Crystal" gallery into
 * resources/icons/<name>[@16|@48].bmp (32-bit BI_BITFIELDS BGRA BMP).
 *
 * Aesthetic: early-2000s corporate Frutiger Aero / Windows Longhorn /
 * KDE 3 Crystal SVG — liquid platinum-chrome metals, translucent sapphire
 * and ice-cyan glass with luminous bottom caustics, crisp machined chamfers,
 * delicate color-matched contours, and subtle soft grounded shadows.
 *
 * Usage:
 *   NODE_PATH=/tmp/ciel-svg-tools/node_modules node tools/draw_icons_svg.mjs resources/icons
 */

import fs from 'fs';
import path from 'path';
import { createRequire } from 'module';

const require = createRequire(import.meta.url);
const { Resvg } = require('@resvg/resvg-js');

const LARGE = new Set([
  'ciel', 'ciel_white', 'computer', 'terminal', 'folder', 'editor',
  'info', 'warning', 'error', 'question', 'taskmgr', 'settings',
  'play', 'pause', 'stop', 'music', 'image', 'calculator',
]);

// --- Shared SVG <defs>: Corporate Liquid-Chrome & Crystal Glass Materials ---

const DEFS = `
  <defs>
    <filter id="sh" x="-22%" y="-22%" width="154%" height="154%">
      <feDropShadow dx="0" dy="5" stdDeviation="3.8" flood-color="#051638" flood-opacity="0.36"/>
    </filter>
    <filter id="shS" x="-22%" y="-22%" width="154%" height="154%">
      <feDropShadow dx="0" dy="2.6" stdDeviation="2.0" flood-color="#051638" flood-opacity="0.30"/>
    </filter>
    <filter id="blur2"><feGaussianBlur stdDeviation="2.0"/></filter>
    <filter id="blur4"><feGaussianBlur stdDeviation="4.4"/></filter>
    <filter id="blur6"><feGaussianBlur stdDeviation="6.5"/></filter>
    <filter id="glowCyan" x="-45%" y="-45%" width="190%" height="190%">
      <feGaussianBlur stdDeviation="3.0" result="g"/>
      <feMerge><feMergeNode in="g"/><feMergeNode in="SourceGraphic"/></feMerge>
    </filter>
    <filter id="glowMint" x="-45%" y="-45%" width="190%" height="190%">
      <feGaussianBlur stdDeviation="2.8" result="g"/>
      <feMerge><feMergeNode in="g"/><feMergeNode in="SourceGraphic"/></feMerge>
    </filter>

    <!-- Liquid Platinum / Angel-Silver Chrome (6-stop horizon metallic reflection) -->
    <linearGradient id="chromeV" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#ffffff"/>
      <stop offset="20%" stop-color="#e6effa"/>
      <stop offset="47%" stop-color="#9eb5d4"/>
      <stop offset="53%" stop-color="#dde9f9"/>
      <stop offset="82%" stop-color="#708cb2"/>
      <stop offset="100%" stop-color="#c2d6ee"/>
    </linearGradient>
    <linearGradient id="chromeD" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#ffffff"/>
      <stop offset="24%" stop-color="#e2edf9"/>
      <stop offset="48%" stop-color="#96afcF"/>
      <stop offset="54%" stop-color="#d8e7f8"/>
      <stop offset="84%" stop-color="#6884aa"/>
      <stop offset="100%" stop-color="#bcd2ec"/>
    </linearGradient>
    <linearGradient id="chromeDark" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#c4d6ec"/>
      <stop offset="44%" stop-color="#627ca0"/>
      <stop offset="54%" stop-color="#8aa4c6"/>
      <stop offset="100%" stop-color="#3c5276"/>
    </linearGradient>
    <linearGradient id="titanium" x1="0" y1="0" x2="0.4" y2="1">
      <stop offset="0%" stop-color="#d6e2f0"/>
      <stop offset="35%" stop-color="#8ea4c2"/>
      <stop offset="52%" stop-color="#5a7294"/>
      <stop offset="78%" stop-color="#7a92b4"/>
      <stop offset="100%" stop-color="#425878"/>
    </linearGradient>

    <!-- Cyber-Angel Crystal Sapphire Glass -->
    <linearGradient id="crystalBlue" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#d2f2ff"/>
      <stop offset="15%" stop-color="#78c4ff"/>
      <stop offset="47%" stop-color="#267ae6"/>
      <stop offset="53%" stop-color="#165cc8"/>
      <stop offset="85%" stop-color="#3494f4"/>
      <stop offset="100%" stop-color="#9ee4ff"/>
    </linearGradient>
    <linearGradient id="crystalBlueSoft" x1="0" y1="0" x2="0.15" y2="1">
      <stop offset="0%" stop-color="#e0f6ff"/>
      <stop offset="25%" stop-color="#8eccff"/>
      <stop offset="58%" stop-color="#4092ee"/>
      <stop offset="86%" stop-color="#226cd6"/>
      <stop offset="100%" stop-color="#82d2ff"/>
    </linearGradient>
    <linearGradient id="crystalBlueDeep" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#68b6fc"/>
      <stop offset="45%" stop-color="#1c62c8"/>
      <stop offset="100%" stop-color="#0c3684"/>
    </linearGradient>
    <linearGradient id="cyberCyan" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#e4ffff"/>
      <stop offset="35%" stop-color="#62dcff"/>
      <stop offset="75%" stop-color="#1c88e0"/>
      <stop offset="100%" stop-color="#88f2ff"/>
    </linearGradient>

    <!-- Crystal Aqua-Emerald Glass -->
    <linearGradient id="crystalEmerald" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#d8ffe2"/>
      <stop offset="18%" stop-color="#74e49c"/>
      <stop offset="48%" stop-color="#28b464"/>
      <stop offset="54%" stop-color="#18904e"/>
      <stop offset="86%" stop-color="#34c876"/>
      <stop offset="100%" stop-color="#9cf6bc"/>
    </linearGradient>

    <!-- Crystal Ruby-Crimson Glass -->
    <linearGradient id="crystalRuby" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#ffd8dc"/>
      <stop offset="18%" stop-color="#f88490"/>
      <stop offset="48%" stop-color="#d63648"/>
      <stop offset="54%" stop-color="#ae1e32"/>
      <stop offset="86%" stop-color="#dc4456"/>
      <stop offset="100%" stop-color="#ff9ea8"/>
    </linearGradient>

    <!-- Celestial Champagne-Gold Metallic Crystal -->
    <linearGradient id="crystalGold" x1="0" y1="0" x2="0.2" y2="1">
      <stop offset="0%" stop-color="#fffad4"/>
      <stop offset="22%" stop-color="#ffe07c"/>
      <stop offset="48%" stop-color="#e4a82e"/>
      <stop offset="55%" stop-color="#c48216"/>
      <stop offset="86%" stop-color="#e6b038"/>
      <stop offset="100%" stop-color="#fff0a6"/>
    </linearGradient>

    <!-- Glass Specular Sheets & Caustics -->
    <linearGradient id="glassShine" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#ffffff" stop-opacity="0.92"/>
      <stop offset="55%" stop-color="#ffffff" stop-opacity="0.34"/>
      <stop offset="100%" stop-color="#ffffff" stop-opacity="0.03"/>
    </linearGradient>
    <linearGradient id="glassDiag" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#ffffff" stop-opacity="0.62"/>
      <stop offset="48%" stop-color="#d6f4ff" stop-opacity="0.16"/>
      <stop offset="100%" stop-color="#ffffff" stop-opacity="0.0"/>
    </linearGradient>
    <radialGradient id="causticCyan" cx="50%" cy="86%" r="56%">
      <stop offset="0%" stop-color="#dcffff" stop-opacity="0.95"/>
      <stop offset="45%" stop-color="#5ed4ff" stop-opacity="0.52"/>
      <stop offset="100%" stop-color="#2276e2" stop-opacity="0"/>
    </radialGradient>
    <radialGradient id="causticMint" cx="50%" cy="86%" r="56%">
      <stop offset="0%" stop-color="#dcffea" stop-opacity="0.92"/>
      <stop offset="45%" stop-color="#5cf09e" stop-opacity="0.48"/>
      <stop offset="100%" stop-color="#18924e" stop-opacity="0"/>
    </radialGradient>
    <radialGradient id="causticRuby" cx="50%" cy="86%" r="56%">
      <stop offset="0%" stop-color="#ffe0e4" stop-opacity="0.90"/>
      <stop offset="45%" stop-color="#ff7888" stop-opacity="0.48"/>
      <stop offset="100%" stop-color="#ae1e32" stop-opacity="0"/>
    </radialGradient>
    <radialGradient id="causticGold" cx="50%" cy="86%" r="56%">
      <stop offset="0%" stop-color="#fffce0" stop-opacity="0.92"/>
      <stop offset="45%" stop-color="#ffd662" stop-opacity="0.48"/>
      <stop offset="100%" stop-color="#c48216" stop-opacity="0"/>
    </radialGradient>

    <!-- Crisp Glass-White Corporate Paper -->
    <linearGradient id="paperG" x1="0" y1="0" x2="0.8" y2="1">
      <stop offset="0%" stop-color="#ffffff"/>
      <stop offset="62%" stop-color="#f0f6fe"/>
      <stop offset="100%" stop-color="#cadcf2"/>
    </linearGradient>

    <!-- Display / CRT Glass Screens -->
    <linearGradient id="scrCiel" x1="0" y1="0" x2="0.2" y2="1">
      <stop offset="0%" stop-color="#0b368e"/>
      <stop offset="46%" stop-color="#2272dc"/>
      <stop offset="80%" stop-color="#64b8fa"/>
      <stop offset="100%" stop-color="#beeaff"/>
    </linearGradient>
    <linearGradient id="scrTerm" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#102240"/>
      <stop offset="50%" stop-color="#071226"/>
      <stop offset="100%" stop-color="#0e2648"/>
    </linearGradient>
    <linearGradient id="scrTask" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#092836"/>
      <stop offset="55%" stop-color="#051824"/>
      <stop offset="100%" stop-color="#0c3444"/>
    </linearGradient>
    <linearGradient id="lcdGlass" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#d2f8fc"/>
      <stop offset="50%" stop-color="#96dce8"/>
      <stop offset="100%" stop-color="#c0f0f8"/>
    </linearGradient>
  </defs>
`;

// --- Reusable Crystal SVG builders -----------------------------------------

function crystalOrb(cx, cy, r, fillGrad, caustic, stroke, inner = '') {
  const id = `orb_${cx}_${cy}_${r}`.replace(/\./g, '_');
  return `
    <g filter="url(#sh)">
      <clipPath id="${id}"><circle cx="${cx}" cy="${cy}" r="${r}"/></clipPath>
      <circle cx="${cx}" cy="${cy}" r="${r}" fill="url(#${fillGrad})" stroke="${stroke}" stroke-width="2.3"/>
      <g clip-path="url(#${id})">
        <ellipse cx="${cx}" cy="${cy + r * 0.82}" rx="${r * 0.84}" ry="${r * 0.50}" fill="url(#${caustic})" filter="url(#blur4)"/>
        <ellipse cx="${cx}" cy="${cy - r * 0.52}" rx="${r * 0.72}" ry="${r * 0.44}" fill="url(#glassShine)"/>
        <circle cx="${cx}" cy="${cy}" r="${r - 2.3}" fill="none" stroke="#ffffff" stroke-width="2.2" stroke-opacity="0.62"/>
      </g>
      ${inner}
    </g>
  `;
}

function paperBase(x = 22, y = 12, w = 84, h = 104, fold = 22, lines = 0) {
  const x2 = x + w;
  const y2 = y + h;
  let ruled = '';
  for (let i = 0; i < lines; i++) {
    const ly = y + 34 + i * 13;
    const lx2 = x2 - 14 - (i === lines - 1 ? 14 : 0);
    ruled += `<line x1="${x + 16}" y1="${ly}" x2="${lx2}" y2="${ly}" stroke="#9eb6d4" stroke-width="2.8" stroke-linecap="round"/>`;
  }
  return `
    <g filter="url(#sh)">
      <path d="M${x} ${y + 3} C${x} ${y + 1} ${x + 1} ${y} ${x + 3} ${y} L${x2 - fold} ${y} L${x2} ${y + fold} L${x2} ${y2 - 3} C${x2} ${y2 - 1} ${x2 - 1} ${y2} ${x2 - 3} ${y2} L${x + 3} ${y2} C${x + 1} ${y2} ${x} ${y2 - 1} ${x} ${y2 - 3} Z"
            fill="url(#paperG)" stroke="#5c789e" stroke-width="2.2"/>
      <path d="M${x + 2.2} ${y + 2.2} L${x2 - fold - 1} ${y + 2.2}" stroke="#ffffff" stroke-width="2"/>
      <path d="M${x2 - fold - 2} ${y + 2} L${x2 - fold - 2} ${y + fold + 4} L${x2 - 1} ${y + fold + 4} L${x2 - fold} ${y + fold} Z"
            fill="#0d2656" fill-opacity="0.16" filter="url(#blur2)"/>
      <path d="M${x2 - fold} ${y} L${x2 - fold} ${y + fold} L${x2} ${y + fold} Z"
            fill="url(#chromeD)" stroke="#5c789e" stroke-width="1.8" stroke-linejoin="round"/>
      ${ruled}
    </g>
  `;
}

function gearPath(cx, cy, rIn, rOut, teeth, holeR) {
  let d = '';
  const step = (Math.PI * 2) / teeth;
  for (let i = 0; i < teeth; i++) {
    const a0 = i * step - step * 0.21;
    const a1 = i * step + step * 0.21;
    const a2 = i * step + step * 0.33;
    const a3 = (i + 1) * step - step * 0.33;
    const p = (r, a) => `${(cx + r * Math.cos(a)).toFixed(1)} ${(cy + r * Math.sin(a)).toFixed(1)}`;
    d += (i === 0 ? `M${p(rOut, a0)}` : ` L${p(rOut, a0)}`);
    d += ` L${p(rOut, a1)} L${p(rIn, a2)} L${p(rIn, a3)}`;
  }
  d += ' Z';
  d += ` M${(cx + holeR).toFixed(1)} ${cy} A${holeR} ${holeR} 0 1 0 ${(cx - holeR).toFixed(1)} ${cy} A${holeR} ${holeR} 0 1 0 ${(cx + holeR).toFixed(1)} ${cy} Z`;
  return d;
}

function folderBase(open = false, extraFront = '') {
  const fp = open
    ? 'M20 58 C20 53 24 50 30 50 L118 46 C123 46 125 50 124 55 L110 105 C109 110 105 113 99 113 L23 113 C17 113 15 110 16 105 Z'
    : 'M10 52 C10 47 14 44 20 44 L112 41 C118 41 121 45 120 51 L111 105 C110 110 106 113 100 113 L24 113 C18 113 15 110 14 105 Z';
  const id = open ? 'fpoClip' : 'fpcClip';
  return `
    <g filter="url(#sh)">
      <!-- Sculpted translucent sapphire back shell with KDE3 Crystal tab -->
      <path d="M15 30 C15 24 19 20 26 20 L49 20 C54 20 57 23 60 28 L64 33 L105 33 C111 33 114 37 114 43 L109 103 C109 108 105 111 99 111 L24 111 C18 111 15 107 15 101 Z"
            fill="url(#crystalBlueDeep)" stroke="#123a7a" stroke-width="2.2"/>
      <path d="M17 30 C17 25 20 22 26 22 L48 22 C53 22 56 25 59 30 L63 35 L105 35 C109 35 112 38 112 42"
            fill="none" stroke="#c8ecff" stroke-width="2" stroke-opacity="0.78"/>
      <!-- Sleek crisp crystal-white sheets inside -->
      <g transform="rotate(-3.5 64 56)">
        <rect x="25" y="28" width="72" height="52" rx="2.5" fill="url(#paperG)" stroke="#6c88ae" stroke-width="1.5"/>
        <line x1="34" y1="39" x2="86" y2="39" stroke="#adc4e2" stroke-width="2" stroke-linecap="round"/>
        <line x1="34" y1="47" x2="78" y2="47" stroke="#c4d6ee" stroke-width="2" stroke-linecap="round"/>
      </g>
      <g transform="rotate(1.5 64 58)">
        <rect x="29" y="33" width="70" height="48" rx="2.5" fill="#ffffff" stroke="#7c98bc" stroke-width="1.4"/>
      </g>
      <!-- Tilted translucent crystal-glass front pocket -->
      <clipPath id="${id}"><path d="${fp}"/></clipPath>
      <path d="${fp}" fill="url(#crystalBlueSoft)" stroke="#16448c" stroke-width="2.3"/>
      <g clip-path="url(#${id})">
        <ellipse cx="64" cy="113" rx="54" ry="26" fill="url(#causticCyan)" filter="url(#blur4)"/>
        <path d="M8 42 L126 39 L126 70 C90 82 44 64 8 76 Z" fill="url(#glassShine)"/>
        <path d="${open ? 'M23 57 C23 53 26 52 31 52 L117 48' : 'M13 51 C13 47 16 46 21 46 L111 43 C116 43 118 45 117 49'}"
              fill="none" stroke="#ffffff" stroke-width="2.5" stroke-opacity="0.88"/>
        <rect x="12" y="107" width="104" height="6" fill="#092864" fill-opacity="0.28" filter="url(#blur2)"/>
      </g>
      ${extraFront}
    </g>
  `;
}

function arrowCrystal(dir, emerald = false) {
  const pts = {
    left:  'M14 64 L62 20 L62 44 L112 44 C115 44 117 46 117 49 L117 79 C117 82 115 84 112 84 L62 84 L62 108 Z',
    right: 'M114 64 L66 20 L66 44 L16 44 C13 44 11 46 11 49 L11 79 C11 82 13 84 16 84 L66 84 L66 108 Z',
    up:    'M64 14 L108 62 L84 62 L84 112 C84 115 82 117 79 117 L49 117 C46 117 44 115 44 112 L44 62 L20 62 Z',
    down:  'M64 114 L108 66 L84 66 L84 16 C84 13 82 11 79 11 L49 11 C46 11 44 13 44 16 L44 66 L20 66 Z',
  }[dir];
  const grad = emerald ? 'crystalEmerald' : 'crystalBlue';
  const caus = emerald ? 'causticMint' : 'causticCyan';
  const edge = emerald ? '#126e3c' : '#144088';
  const cid = `arr_${dir}`;
  return `
    <g filter="url(#sh)">
      <clipPath id="${cid}"><path d="${pts}"/></clipPath>
      <path d="${pts}" fill="url(#${grad})" stroke="${edge}" stroke-width="2.4" stroke-linejoin="round"/>
      <g clip-path="url(#${cid})">
        <ellipse cx="64" cy="108" rx="48" ry="26" fill="url(#${caus})" filter="url(#blur4)"/>
        <path d="M8 10 L120 10 L120 62 C86 72 42 54 8 66 Z" fill="url(#glassShine)"/>
        <path d="${pts}" fill="none" stroke="#ffffff" stroke-width="3.6" stroke-opacity="0.45" stroke-linejoin="round"/>
      </g>
    </g>
  `;
}

function curvedArrow(mirror = false) {
  const tr = mirror ? 'transform="translate(128 0) scale(-1 1)"' : '';
  const pathD = 'M14 44 L54 14 L54 34 L72 34 C99 34 116 52 116 74 C116 96 98 112 72 112 L38 112 L38 92 L72 92 C86 92 96 84 96 74 C96 63 86 54 72 54 L54 54 L54 74 Z';
  return `
    <g ${tr} filter="url(#sh)">
      <clipPath id="ca_${mirror ? 'r' : 'l'}"><path d="${pathD}"/></clipPath>
      <path d="${pathD}" fill="url(#crystalBlue)" stroke="#144088" stroke-width="2.4" stroke-linejoin="round"/>
      <g clip-path="url(#ca_${mirror ? 'r' : 'l'})">
        <ellipse cx="64" cy="112" rx="48" ry="24" fill="url(#causticCyan)" filter="url(#blur4)"/>
        <path d="M8 10 L122 10 L122 64 C84 74 44 54 8 66 Z" fill="url(#glassShine)"/>
      </g>
    </g>
  `;
}

function monitor34(scrGrad, scrContent, dark = false) {
  return `
    <g filter="url(#sh)">
      <!-- Brushed liquid-chrome sculpted oval base -->
      <ellipse cx="66" cy="110" rx="34" ry="8.5" fill="url(#chromeD)" stroke="#445c80" stroke-width="2.1"/>
      <ellipse cx="65" cy="108" rx="25" ry="4.5" fill="#ffffff" fill-opacity="0.58"/>
      <path d="M55 88 L77 86 C78 96 81 103 83 107 L49 107 C51 103 54 96 55 88 Z"
            fill="url(#chromeV)" stroke="#445c80" stroke-width="2"/>
      <!-- 3/4 angled brushed-titanium rear depth casing -->
      <path d="M13 24 C13 19 17 16 23 14 L36 11 L38 89 L22 84 C16 82 13 78 13 72 Z"
            fill="url(#chromeDark)" stroke="#40587c" stroke-width="2.1"/>
      <!-- Precision angled liquid-chrome front bezel -->
      <path d="M28 13 C28 9 32 7 37 8 L112 15 C117 16 119 20 119 25 L116 86 C116 91 112 94 107 94 L34 90 C29 89 27 86 27 81 Z"
            fill="url(#chromeD)" stroke="#40587c" stroke-width="2.2"/>
      <path d="M31 14 C31 11 34 10 38 10 L111 17 C115 18 116 21 116 24"
            fill="none" stroke="#ffffff" stroke-width="2.2" stroke-opacity="0.92"/>
      <!-- Recessed crystal glass viewport -->
      <clipPath id="m34_${scrGrad}">
        <path d="M37 19 L109 25 L107 81 L37 78 Z"/>
      </clipPath>
      <path d="M37 19 L109 25 L107 81 L37 78 Z"
            fill="url(#${scrGrad})" stroke="${dark ? '#183254' : '#184488'}" stroke-width="2"/>
      <g clip-path="url(#m34_${scrGrad})">
        ${scrContent}
        <path d="M35 17 L105 23 L63 82 L35 80 Z" fill="url(#glassDiag)" opacity="${dark ? '0.45' : '0.60'}"/>
      </g>
      <!-- Glowing cyber-cyan status LED -->
      <circle cx="100" cy="87" r="3" fill="#78fff2" filter="url(#glowCyan)"/>
      <circle cx="100" cy="87" r="1.6" fill="#ffffff"/>
    </g>
  `;
}

function speakerMetallic() {
  return `
    <g filter="url(#sh)">
      <path d="M14 48 C14 44 17 42 21 42 L38 42 L68 18 C71 16 74 18 74 22 L74 106 C74 110 71 112 68 110 L38 86 L21 86 C17 86 14 84 14 80 Z"
            fill="url(#chromeD)" stroke="#445c80" stroke-width="2.3" stroke-linejoin="round"/>
      <path d="M17 46 L39 46 L68 23" fill="none" stroke="#ffffff" stroke-width="2.4" stroke-opacity="0.88" stroke-linecap="round"/>
      <!-- Recessed metallic acoustic woofer ellipse -->
      <ellipse cx="72" cy="64" rx="7" ry="40" fill="url(#chromeDark)" stroke="#445c80" stroke-width="1.8"/>
      <ellipse cx="73" cy="64" rx="3.5" ry="18" fill="url(#crystalBlue)" fill-opacity="0.72"/>
    </g>
  `;
}

// Smooth cubic-Bezier Cyber-Angel Swallow emblem (Ciel brand)
const SWALLOW_PATH =
  'M26 22 C54 28 74 36 90 46 C98 39 109 38 119 42 C110 47 104 56 95 66 C81 80 56 94 28 110 C44 90 56 76 61 70 C50 71 34 75 10 83 C28 73 36 69 40 67 C29 67 21 67 16 66 C38 61 54 55 67 48 C62 39 48 31 26 22 Z';

// --- All 66 Corporate Cyber-Angel Crystal SVG Icons ------------------------

const ICONS = {
  ciel: () => `
    <path d="${SWALLOW_PATH}" fill="url(#crystalBlueDeep)"/>
    <clipPath id="swC"><path d="${SWALLOW_PATH}"/></clipPath>
    <g clip-path="url(#swC)">
      <path d="M8 18 L122 18 L122 58 C84 64 46 52 8 62 Z" fill="url(#glassShine)" opacity="0.45"/>
    </g>
  `,

  ciel_white: () => `<path d="${SWALLOW_PATH}" fill="#ffffff"/>`,

  folder: () => folderBase(false),

  folder_open: () => folderBase(true),

  menu_folder: () => folderBase(false, `
    <g filter="url(#shS)">
      <rect x="34" y="72" width="14" height="14" rx="3.5" fill="url(#chromeV)" stroke="#144088" stroke-width="1.6"/>
      <rect x="57" y="72" width="14" height="14" rx="3.5" fill="url(#chromeV)" stroke="#144088" stroke-width="1.6"/>
      <rect x="80" y="72" width="14" height="14" rx="3.5" fill="url(#chromeV)" stroke="#144088" stroke-width="1.6"/>
    </g>
  `),

  new_folder: () => folderBase(false, `
    ${crystalOrb(95, 92, 26, 'crystalEmerald', 'causticMint', '#126e3c', `
      <path d="M95 79 L95 105 M82 92 L108 92" stroke="#ffffff" stroke-width="8" stroke-linecap="round"/>
    `)}
  `),

  computer: () => monitor34('scrCiel', `
    <path d="M33 62 C55 48 82 74 113 56 L113 84 L33 84 Z" fill="#b4ecff" fill-opacity="0.34" filter="url(#blur2)"/>
    <path d="M33 64 C55 50 82 74 113 56" fill="none" stroke="#ffffff" stroke-width="2.4" stroke-opacity="0.82"/>
    <path d="M33 70 C62 60 80 76 113 65" fill="none" stroke="#d8f6ff" stroke-width="1.4" stroke-opacity="0.68"/>
  `, false),

  display: () => monitor34('scrCiel', `
    <circle cx="88" cy="40" r="11" fill="#d8f8ff" fill-opacity="0.72" filter="url(#blur2)"/>
    <circle cx="88" cy="40" r="6" fill="#ffffff" fill-opacity="0.9"/>
    <path d="M33 65 C58 52 84 72 113 58 L113 84 L33 84 Z" fill="#9ce0ff" fill-opacity="0.35"/>
    <path d="M33 66 C58 52 84 72 113 58" fill="none" stroke="#ffffff" stroke-width="2" stroke-opacity="0.8"/>
  `, false),

  terminal: () => `
    <g filter="url(#sh)">
      <!-- Brushed liquid-chrome machined console chassis -->
      <rect x="10" y="16" width="108" height="96" rx="10" fill="url(#chromeD)" stroke="#40587c" stroke-width="2.3"/>
      <rect x="12.5" y="18.5" width="103" height="91" rx="8" fill="none" stroke="#ffffff" stroke-width="1.8" stroke-opacity="0.88"/>
      <!-- Glossy sapphire crystal window chrome bar -->
      <clipPath id="termBar">
        <path d="M16 23 C16 20 18 19 21 19 L107 19 C110 19 112 20 112 23 L112 36 L16 36 Z"/>
      </clipPath>
      <path d="M16 23 C16 20 18 19 21 19 L107 19 C110 19 112 20 112 23 L112 36 L16 36 Z"
            fill="url(#crystalBlue)" stroke="#144088" stroke-width="1.6"/>
      <g clip-path="url(#termBar)">
        <rect x="16" y="19" width="96" height="8.5" fill="url(#glassShine)"/>
      </g>
      <circle cx="26" cy="27.5" r="2.8" fill="#c4f2ff" stroke="#123e84" stroke-width="0.9"/>
      <circle cx="36" cy="27.5" r="2.8" fill="#9cfad0" stroke="#146444" stroke-width="0.9"/>
      <!-- Recessed deep obsidian-sapphire glass console viewport -->
      <clipPath id="termScr"><rect x="17" y="40" width="94" height="64" rx="4"/></clipPath>
      <rect x="17" y="40" width="94" height="64" rx="4" fill="url(#scrTerm)" stroke="#183052" stroke-width="2"/>
      <g clip-path="url(#termScr)">
        <ellipse cx="48" cy="72" rx="34" ry="24" fill="#20dca8" fill-opacity="0.16" filter="url(#blur6)"/>
        <path d="M15 38 L104 38 L52 106 L15 106 Z" fill="url(#glassDiag)" opacity="0.52"/>
        <path d="M30 56 L50 70 L30 84" fill="none" stroke="#58ffbc" stroke-width="7.5" stroke-linecap="round" stroke-linejoin="round" filter="url(#glowMint)"/>
        <path d="M30 56 L50 70 L30 84" fill="none" stroke="#ecfff6" stroke-width="3.2" stroke-linecap="round" stroke-linejoin="round"/>
        <line x1="60" y1="84" x2="90" y2="84" stroke="#8ce4ff" stroke-width="7" stroke-linecap="round" filter="url(#glowCyan)"/>
        <line x1="60" y1="84" x2="90" y2="84" stroke="#ffffff" stroke-width="3" stroke-linecap="round"/>
      </g>
    </g>
  `,

  taskmgr: () => `
    <g filter="url(#sh)">
      <ellipse cx="64" cy="111" rx="32" ry="8" fill="url(#chromeD)" stroke="#445c80" stroke-width="2"/>
      <ellipse cx="64" cy="109" rx="23" ry="4" fill="#ffffff" fill-opacity="0.58"/>
      <path d="M54 90 L74 90 L78 108 L50 108 Z" fill="url(#chromeV)" stroke="#445c80" stroke-width="2"/>
      <rect x="10" y="14" width="108" height="78" rx="9" fill="url(#chromeD)" stroke="#40587c" stroke-width="2.2"/>
      <rect x="12.5" y="16.5" width="103" height="73" rx="7.5" fill="none" stroke="#ffffff" stroke-width="1.8" stroke-opacity="0.9"/>
      <clipPath id="taskScr"><rect x="18" y="22" width="92" height="58" rx="3.5"/></clipPath>
      <rect x="18" y="22" width="92" height="58" rx="3.5" fill="url(#scrTask)" stroke="#143046" stroke-width="2"/>
      <g clip-path="url(#taskScr)">
        <g stroke="#2c8c9c" stroke-opacity="0.36" stroke-width="1.2">
          <line x1="36" y1="22" x2="36" y2="80"/><line x1="54" y1="22" x2="54" y2="80"/>
          <line x1="72" y1="22" x2="72" y2="80"/><line x1="90" y1="22" x2="90" y2="80"/>
          <line x1="18" y1="36" x2="110" y2="36"/><line x1="18" y1="51" x2="110" y2="51"/>
          <line x1="18" y1="66" x2="110" y2="66"/>
        </g>
        <path d="M18 58 L38 58 L46 31 L56 71 L68 41 L76 58 L110 58 L110 80 L18 80 Z"
              fill="#3cf6c0" fill-opacity="0.18"/>
        <path d="M18 58 L38 58 L46 31 L56 71 L68 41 L76 58 L110 58"
              fill="none" stroke="#4cffba" stroke-width="5.5" stroke-linecap="round" stroke-linejoin="round" filter="url(#glowMint)"/>
        <path d="M18 58 L38 58 L46 31 L56 71 L68 41 L76 58 L110 58"
              fill="none" stroke="#f0fff8" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"/>
        <path d="M16 20 L100 20 L50 82 L16 82 Z" fill="url(#glassDiag)" opacity="0.45"/>
      </g>
      <circle cx="101" cy="86" r="2.8" fill="#78ffe0" filter="url(#glowCyan)"/>
    </g>
  `,

  settings: (small) => small ? `
    <g>
      <path d="${gearPath(64, 64, 34, 48, 8, 14)}" fill="url(#chromeD)" fill-rule="evenodd" stroke="#364e72" stroke-width="4"/>
      <circle cx="64" cy="64" r="24" fill="none" stroke="url(#crystalBlue)" stroke-width="9"/>
    </g>
  ` : `
    <g filter="url(#sh)">
      <!-- Upper-right translucent sapphire crystal gear -->
      <path d="${gearPath(88, 42, 20, 28, 8, 9)}" fill="url(#crystalBlue)" fill-rule="evenodd" stroke="#14448e" stroke-width="2.1"/>
      <circle cx="88" cy="42" r="14.5" fill="none" stroke="#d2f2ff" stroke-width="2.2" stroke-opacity="0.8"/>
      <!-- Main sculpted liquid-chrome machined gear -->
      <path d="${gearPath(50, 76, 30, 42, 8, 13)}" fill="url(#chromeD)" fill-rule="evenodd" stroke="#40587c" stroke-width="2.3"/>
      <circle cx="50" cy="76" r="24" fill="none" stroke="#ffffff" stroke-width="2.4" stroke-opacity="0.88"/>
      <circle cx="50" cy="76" r="19" fill="none" stroke="url(#crystalBlue)" stroke-width="5.5"/>
      <circle cx="50" cy="76" r="14.5" fill="none" stroke="#466086" stroke-width="1.6"/>
      <ellipse cx="42" cy="60" rx="18" ry="8" transform="rotate(-24 42 60)" fill="#ffffff" fill-opacity="0.40" filter="url(#blur2)"/>
    </g>
  `,

  file: () => paperBase(24, 12, 80, 104, 22, 0),

  text: () => paperBase(24, 12, 80, 104, 22, 5),

  editor: () => `
    <g filter="url(#sh)">
      <!-- Corporate glass-white document with cyan margin rule -->
      <path d="M18 12 L75 12 L95 32 L95 114 C95 116 93 118 91 118 L22 118 C19 118 18 116 18 114 Z"
            fill="url(#paperG)" stroke="#5c789e" stroke-width="2.1"/>
      <path d="M20 14 L74 14 L74 33 L93 33" fill="none" stroke="#ffffff" stroke-width="2"/>
      <path d="M73 14 L73 36 L94 36 L75 32 Z" fill="#102c60" fill-opacity="0.16" filter="url(#blur2)"/>
      <path d="M75 12 L75 32 L95 32 Z" fill="url(#chromeD)" stroke="#5c789e" stroke-width="1.8" stroke-linejoin="round"/>
      <line x1="31" y1="22" x2="31" y2="112" stroke="#6cb8fc" stroke-width="1.8" stroke-opacity="0.78"/>
      <g stroke="#a2bad8" stroke-width="2.6" stroke-linecap="round">
        <line x1="38" y1="42" x2="82" y2="42"/><line x1="38" y1="54" x2="84" y2="54"/>
        <line x1="38" y1="66" x2="78" y2="66"/><line x1="38" y1="78" x2="70" y2="78"/>
        <line x1="38" y1="90" x2="62" y2="90"/>
      </g>
      <!-- Executive chrome & sapphire crystal fountain stylus (corporate Y2K, not cartoon!) -->
      <path d="M112 34 L122 44 L66 102 L48 108 L54 90 Z" fill="#0a204c" fill-opacity="0.22" filter="url(#blur2)"/>
      <g>
        <!-- Brushed-chrome tapered nib cone & sapphire ink point -->
        <polygon points="52,86 64,98 46,104" fill="url(#chromeV)" stroke="#445c80" stroke-width="1.6" stroke-linejoin="round"/>
        <polygon points="48,96 54,102 46,104" fill="#14448e"/>
        <!-- Glossy sapphire-crystal lacquered pen barrel -->
        <polygon points="98,38 110,50 64,98 52,86" fill="url(#crystalBlue)" stroke="#123c84" stroke-width="1.9" stroke-linejoin="round"/>
        <line x1="56" y1="86" x2="100" y2="42" stroke="#dcffff" stroke-width="3.2" stroke-opacity="0.82"/>
        <!-- Gleaming liquid-chrome cap collar & pocket clip -->
        <polygon points="103,33 115,45 109,51 97,39" fill="url(#chromeV)" stroke="#445c80" stroke-width="1.6" stroke-linejoin="round"/>
        <path d="M108 28 C111 25 116 25 119 28 L120 29 C123 32 123 37 120 40 L115 45 L103 33 Z"
              fill="url(#chromeD)" stroke="#445c80" stroke-width="1.8"/>
        <line x1="94" y1="36" x2="106" y2="24" stroke="#ffffff" stroke-width="2.4" stroke-linecap="round" stroke-opacity="0.85"/>
      </g>
    </g>
  `,

  image: () => `
    <g filter="url(#sh)">
      <!-- Brushed-silver & crystal-white photo frame -->
      <rect x="8" y="16" width="112" height="96" rx="5" fill="url(#chromeV)" stroke="#526c92" stroke-width="2.2"/>
      <rect x="10.5" y="18.5" width="107" height="91" rx="3.5" fill="none" stroke="#ffffff" stroke-width="2"/>
      <clipPath id="picClip"><rect x="16" y="24" width="96" height="78" rx="1.5"/></clipPath>
      <g clip-path="url(#picClip)">
        <rect x="16" y="24" width="96" height="46" fill="url(#scrCiel)"/>
        <g fill="#ffffff" filter="url(#blur2)" opacity="0.90">
          <circle cx="76" cy="44" r="12"/><circle cx="90" cy="46" r="11"/>
          <circle cx="64" cy="48" r="9"/><circle cx="101" cy="49" r="8"/>
          <circle cx="34" cy="42" r="8"/><circle cx="44" cy="44" r="6"/>
        </g>
        <linearGradient id="seaG" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0%" stop-color="#1490c6"/>
          <stop offset="55%" stop-color="#40d4e0"/>
          <stop offset="100%" stop-color="#aef8f0"/>
        </linearGradient>
        <rect x="16" y="66" width="96" height="19" fill="url(#seaG)"/>
        <linearGradient id="sandG" x1="0" y1="0" x2="0" y2="1">
          <stop offset="0%" stop-color="#fff4d6"/>
          <stop offset="100%" stop-color="#d4b482"/>
        </linearGradient>
        <path d="M16 102 L16 90 C44 86 78 78 112 75 L112 102 Z" fill="url(#sandG)"/>
        <path d="M14 22 L106 22 L54 102 L14 102 Z" fill="url(#glassDiag)" opacity="0.34"/>
      </g>
      <rect x="16" y="24" width="96" height="78" rx="1.5" fill="none" stroke="#58749c" stroke-width="1.4"/>
    </g>
  `,

  image_file: () => ICONS.image(),

  wallpaper: () => ICONS.image(),

  music: () => `
    <g filter="url(#sh)">
      <clipPath id="cdClip">
        <path d="M64 10 A54 54 0 1 0 64 118 A54 54 0 1 0 64 10 Z M64 52 A12 12 0 1 1 64 76 A12 12 0 1 1 64 52 Z" clip-rule="evenodd"/>
      </clipPath>
      <path d="M64 10 A54 54 0 1 0 64 118 A54 54 0 1 0 64 10 Z M64 52 A12 12 0 1 1 64 76 A12 12 0 1 1 64 52 Z"
            fill="url(#chromeD)" fill-rule="evenodd" stroke="#526c92" stroke-width="2.1"/>
      <g clip-path="url(#cdClip)">
        <g filter="url(#blur6)" opacity="0.76">
          <path d="M64 64 L8 34 L48 6 Z" fill="#a898ff"/>
          <path d="M64 64 L120 94 L80 122 Z" fill="#5cd4ff"/>
          <path d="M64 64 L112 24 L126 68 Z" fill="#70f8d6"/>
          <path d="M64 64 L16 104 L4 62 Z" fill="#f8a4d4"/>
          <path d="M64 64 L54 6 L92 12 Z" fill="#ffffff"/>
          <path d="M64 64 L74 122 L36 116 Z" fill="#ffffff"/>
        </g>
        <path d="M64 64 L88 6 L112 28 Z" fill="#ffffff" fill-opacity="0.64" filter="url(#blur2)"/>
        <path d="M64 64 L40 122 L16 100 Z" fill="#ffffff" fill-opacity="0.54" filter="url(#blur2)"/>
      </g>
      <circle cx="64" cy="64" r="22" fill="#e8f4ff" fill-opacity="0.56" stroke="#829ec2" stroke-width="1.8"/>
      <circle cx="64" cy="64" r="15.5" fill="none" stroke="#ffffff" stroke-width="1.6" stroke-opacity="0.88"/>
      <circle cx="64" cy="64" r="11.5" fill="none" stroke="#526c92" stroke-width="1.8"/>
      <circle cx="64" cy="64" r="52.5" fill="none" stroke="#ffffff" stroke-width="1.8" stroke-opacity="0.78"/>
    </g>
  `,

  audio_file: () => `
    ${paperBase(22, 12, 84, 104, 22, 0)}
    <g filter="url(#shS)">
      <path d="M52 46 L90 38 L90 50 L52 58 Z" fill="url(#crystalBlue)" stroke="#123c84" stroke-width="1.8" stroke-linejoin="round"/>
      <line x1="55" y1="50" x2="55" y2="88" stroke="#1854b8" stroke-width="6.5" stroke-linecap="round"/>
      <line x1="87" y1="44" x2="87" y2="82" stroke="#1854b8" stroke-width="6.5" stroke-linecap="round"/>
      <ellipse cx="47" cy="90" rx="12" ry="8.5" transform="rotate(-16 47 90)" fill="url(#crystalBlue)" stroke="#123c84" stroke-width="1.8"/>
      <ellipse cx="79" cy="84" rx="12" ry="8.5" transform="rotate(-16 79 84)" fill="url(#crystalBlue)" stroke="#123c84" stroke-width="1.8"/>
      <ellipse cx="44" cy="87" rx="4.5" ry="2.2" transform="rotate(-16 44 87)" fill="#ffffff" fill-opacity="0.75"/>
      <ellipse cx="76" cy="81" rx="4.5" ry="2.2" transform="rotate(-16 76 81)" fill="#ffffff" fill-opacity="0.75"/>
    </g>
  `,

  app: () => `
    <g filter="url(#sh)">
      <rect x="10" y="16" width="108" height="96" rx="8" fill="url(#paperG)" stroke="#48648c" stroke-width="2.2"/>
      <clipPath id="appBar"><path d="M11 23 C11 19 14 17 18 17 L110 17 C114 17 117 19 117 23 L117 40 L11 40 Z"/></clipPath>
      <path d="M11 23 C11 19 14 17 18 17 L110 17 C114 17 117 19 117 23 L117 40 L11 40 Z" fill="url(#crystalBlue)" stroke="#144088" stroke-width="1.6"/>
      <g clip-path="url(#appBar)"><rect x="11" y="17" width="106" height="11" fill="url(#glassShine)"/></g>
      <circle cx="105" cy="28.5" r="3.4" fill="#ffc4cc" stroke="#962034" stroke-width="1"/>
      <circle cx="94" cy="28.5" r="3.4" fill="#c8ecff" stroke="#144088" stroke-width="1"/>
      <rect x="12" y="41" width="104" height="13" fill="url(#chromeV)"/>
      <line x1="12" y1="54" x2="116" y2="54" stroke="#9cb4d2" stroke-width="1.5"/>
      <rect x="22" y="64" width="32" height="28" rx="4" fill="url(#crystalBlueSoft)" stroke="#184890" stroke-width="1.6"/>
      <g stroke="#96b0d0" stroke-width="3" stroke-linecap="round">
        <line x1="64" y1="70" x2="104" y2="70"/><line x1="64" y1="81" x2="100" y2="81"/><line x1="64" y1="92" x2="88" y2="92"/>
      </g>
    </g>
  `,

  desktop: () => `
    <g filter="url(#sh)">
      <rect x="10" y="16" width="108" height="92" rx="8" fill="url(#scrCiel)" stroke="#144088" stroke-width="2.3"/>
      <clipPath id="dskClip"><rect x="12" y="18" width="104" height="88" rx="6.5"/></clipPath>
      <g clip-path="url(#dskClip)">
        <path d="M8 72 C40 52 84 86 122 62 L122 92 L8 92 Z" fill="#b4ecff" fill-opacity="0.32" filter="url(#blur2)"/>
        <path d="M8 74 C40 54 84 86 122 62" fill="none" stroke="#ffffff" stroke-width="2.2" stroke-opacity="0.8"/>
        <!-- Mini chrome taskbar + sapphire start button -->
        <rect x="12" y="90" width="104" height="16" fill="url(#chromeV)"/>
        <rect x="15" y="92.5" width="22" height="11" rx="3" fill="url(#crystalBlue)"/>
        <!-- Mini desktop icons & floating crystal window -->
        <rect x="20" y="26" width="14" height="12" rx="2.5" fill="#d4f2ff" stroke="#184a92" stroke-width="1.2"/>
        <rect x="20" y="46" width="14" height="12" rx="2.5" fill="#e6f2fc" stroke="#48648c" stroke-width="1.2"/>
        <g filter="url(#shS)">
          <rect x="48" y="30" width="58" height="44" rx="4" fill="#ffffff" stroke="#184a92" stroke-width="1.6"/>
          <rect x="49" y="31" width="56" height="11" rx="3" fill="url(#crystalBlue)"/>
        </g>
      </g>
      <rect x="12" y="18" width="104" height="88" rx="6.5" fill="none" stroke="#ffffff" stroke-width="1.6" stroke-opacity="0.6"/>
    </g>
  `,

  info: () => crystalOrb(64, 64, 52, 'crystalBlue', 'causticCyan', '#123e88', `
    <g filter="url(#shS)" fill="#ffffff">
      <circle cx="64" cy="36" r="9.5"/>
      <rect x="55" y="54" width="18" height="44" rx="5.5"/>
    </g>
  `),

  question: () => crystalOrb(64, 64, 52, 'crystalBlue', 'causticCyan', '#123e88', `
    <g filter="url(#shS)" fill="none" stroke="#ffffff" stroke-width="12" stroke-linecap="round">
      <path d="M46 47 C46 34 55 28 65 28 C75 28 83 34 83 44 C83 54 74 58 67 63 C64 66 64 70 64 74"/>
    </g>
    <circle cx="64" cy="94" r="7.5" fill="#ffffff" filter="url(#shS)"/>
  `),

  help: () => ICONS.question(),

  error: () => crystalOrb(64, 64, 52, 'crystalRuby', 'causticRuby', '#8e1628', `
    <path d="M43 43 L85 85 M85 43 L43 85" stroke="#ffffff" stroke-width="13" stroke-linecap="round" filter="url(#shS)"/>
  `),

  power: () => crystalOrb(64, 64, 52, 'crystalRuby', 'causticRuby', '#8e1628', `
    <g filter="url(#shS)" fill="none" stroke="#ffffff" stroke-width="10.5" stroke-linecap="round">
      <path d="M46 44 A27 27 0 1 0 82 44"/>
      <line x1="64" y1="28" x2="64" y2="58"/>
    </g>
  `),

  restart: () => crystalOrb(64, 64, 52, 'crystalEmerald', 'causticMint', '#126c3a', `
    <g filter="url(#shS)">
      <path d="M84 42 A28 28 0 1 0 92 68" fill="none" stroke="#ffffff" stroke-width="10.5" stroke-linecap="round"/>
      <polygon points="72,22 100,32 76,54" fill="#ffffff"/>
    </g>
  `),

  warning: () => `
    <g filter="url(#sh)">
      <clipPath id="warnC"><path d="M64 12 L118 108 C120 112 117 116 112 116 L16 116 C11 116 8 112 10 108 Z"/></clipPath>
      <path d="M64 12 L118 108 C120 112 117 116 112 116 L16 116 C11 116 8 112 10 108 Z"
            fill="url(#crystalGold)" stroke="#925e0e" stroke-width="2.5" stroke-linejoin="round"/>
      <g clip-path="url(#warnC)">
        <ellipse cx="64" cy="116" rx="54" ry="26" fill="url(#causticGold)" filter="url(#blur4)"/>
        <path d="M8 10 L120 10 L120 66 C88 74 44 58 8 68 Z" fill="url(#glassShine)"/>
        <path d="M64 16 L114 112 L14 112 Z" fill="none" stroke="#ffffff" stroke-width="3" stroke-opacity="0.65"/>
      </g>
      <rect x="57" y="44" width="14" height="38" rx="5" fill="#2c2414"/>
      <circle cx="64" cy="96" r="7.5" fill="#2c2414"/>
    </g>
  `,

  close: () => `
    <g filter="url(#sh)">
      <path d="M28 28 L100 100 M100 28 L28 100" stroke="#8e1628" stroke-width="22" stroke-linecap="round"/>
      <path d="M28 28 L100 100 M100 28 L28 100" stroke="url(#crystalRuby)" stroke-width="17" stroke-linecap="round"/>
      <path d="M28 26 L98 96 M98 26 L28 96" stroke="#ffffff" stroke-width="3.5" stroke-linecap="round" stroke-opacity="0.5"/>
    </g>
  `,

  delete: () => {
    let wires = '';
    for (let i = -5; i <= 5; i++) {
      const xTop = 64 + i * 11;
      wires += `<line x1="${xTop - 16}" y1="30" x2="${xTop + 26}" y2="114" stroke="#ffffff" stroke-width="1.8" stroke-opacity="0.72"/>`;
      wires += `<line x1="${xTop + 16}" y1="30" x2="${xTop - 26}" y2="114" stroke="#526c92" stroke-width="1.5" stroke-opacity="0.66"/>`;
    }
    return `
      <g filter="url(#sh)">
        <clipPath id="binClip">
          <path d="M24 30 L104 30 L92 108 C91 114 79 118 64 118 C49 118 37 114 36 108 Z"/>
        </clipPath>
        <path d="M24 30 L104 30 L92 108 C91 114 79 118 64 118 C49 118 37 114 36 108 Z"
              fill="url(#chromeD)" fill-opacity="0.74" stroke="#486084" stroke-width="2.2"/>
        <ellipse cx="64" cy="30" rx="40" ry="12" fill="url(#chromeDark)" stroke="#486084" stroke-width="2.2"/>
        <ellipse cx="64" cy="32" rx="34" ry="8" fill="#466084" fill-opacity="0.55"/>
        <g clip-path="url(#binClip)">
          ${wires}
          <rect x="20" y="28" width="22" height="92" fill="#243c62" fill-opacity="0.22" filter="url(#blur4)"/>
          <rect x="86" y="28" width="22" height="92" fill="#243c62" fill-opacity="0.26" filter="url(#blur4)"/>
          <rect x="46" y="28" width="18" height="92" fill="#ffffff" fill-opacity="0.34" filter="url(#blur4)"/>
        </g>
        <path d="M36 106 C38 113 50 117 64 117 C78 117 90 113 92 106"
              fill="none" stroke="url(#chromeV)" stroke-width="5" stroke-linecap="round"/>
        <path d="M24 30 C24 37 42 42 64 42 C86 42 104 37 104 30"
              fill="none" stroke="#ffffff" stroke-width="3.6" stroke-linecap="round"/>
        <ellipse cx="64" cy="30" rx="40" ry="12" fill="none" stroke="#486084" stroke-width="2"/>
      </g>
    `;
  },

  search: () => `
    <g filter="url(#sh)">
      <path d="M74 74 L112 112" stroke="#183a74" stroke-width="16" stroke-linecap="round"/>
      <path d="M74 74 L112 112" stroke="url(#chromeD)" stroke-width="11" stroke-linecap="round"/>
      <path d="M76 72 L110 106" stroke="#ffffff" stroke-width="3" stroke-linecap="round" stroke-opacity="0.75"/>
      <clipPath id="lensClip"><circle cx="52" cy="52" r="34"/></clipPath>
      <radialGradient id="lensG" cx="38%" cy="34%" r="65%">
        <stop offset="0%" stop-color="#ffffff" stop-opacity="0.94"/>
        <stop offset="48%" stop-color="#b6e6ff" stop-opacity="0.68"/>
        <stop offset="84%" stop-color="#5cb2f8" stop-opacity="0.78"/>
        <stop offset="100%" stop-color="#226ed6" stop-opacity="0.90"/>
      </radialGradient>
      <circle cx="52" cy="52" r="34" fill="url(#lensG)"/>
      <g clip-path="url(#lensClip)">
        <ellipse cx="52" cy="76" rx="24" ry="12" fill="#d8ffff" fill-opacity="0.74" filter="url(#blur4)"/>
        <path d="M22 44 C26 22 72 16 82 40 C66 48 38 42 22 44 Z" fill="url(#glassShine)"/>
      </g>
      <circle cx="52" cy="52" r="35" fill="none" stroke="url(#chromeD)" stroke-width="9"/>
      <circle cx="52" cy="52" r="39.5" fill="none" stroke="#445c80" stroke-width="2"/>
      <circle cx="52" cy="52" r="30.5" fill="none" stroke="#445c80" stroke-width="1.6"/>
      <path d="M26 32 A35 35 0 0 1 74 26" fill="none" stroke="#ffffff" stroke-width="2.5" stroke-linecap="round" stroke-opacity="0.92"/>
    </g>
  `,

  home: () => `
    <g filter="url(#sh)">
      <!-- Sleek architectural platinum & sapphire-crystal home (corporate Y2K, not cartoon!) -->
      <polygon points="84,56 106,50 106,108 84,115" fill="url(#chromeDark)" stroke="#445c80" stroke-width="2" stroke-linejoin="round"/>
      <polygon points="24,56 84,56 84,115 24,115" fill="url(#chromeV)" stroke="#445c80" stroke-width="2.1" stroke-linejoin="round"/>
      <line x1="26" y1="58" x2="82" y2="58" stroke="#ffffff" stroke-width="2"/>
      <!-- Glowing sapphire glass architectural windows -->
      <rect x="33" y="68" width="18" height="18" rx="2" fill="url(#crystalBlue)" stroke="#144088" stroke-width="1.6"/>
      <path d="M34 69 L50 69 L50 77 L34 79 Z" fill="url(#glassShine)" opacity="0.7"/>
      <rect x="90" y="66" width="10" height="16" rx="1.5" fill="url(#crystalBlue)" stroke="#144088" stroke-width="1.3"/>
      <!-- Sleek recessed chrome-framed glass doorway -->
      <rect x="59" y="74" width="18" height="41" rx="2" fill="url(#crystalBlueDeep)" stroke="#144088" stroke-width="1.8"/>
      <rect x="61" y="76" width="14" height="18" fill="url(#glassShine)" opacity="0.45"/>
      <circle cx="72" cy="96" r="2" fill="#d8f8ff"/>
      <!-- Faceted translucent sapphire-crystal pitched roof -->
      <clipPath id="roofC"><path d="M54 12 L119 54 L103 61 L54 27 L24 62 L9 59 Z"/></clipPath>
      <path d="M54 12 L119 54 L103 61 L54 27 L24 62 L9 59 Z"
            fill="url(#crystalBlue)" stroke="#123c84" stroke-width="2.3" stroke-linejoin="round"/>
      <g clip-path="url(#roofC)">
        <path d="M54 12 L118 54 L106 58 L54 22 L16 58 Z" fill="url(#glassShine)" opacity="0.65"/>
      </g>
    </g>
  `,

  back: () => arrowCrystal('left', false),
  forward: () => arrowCrystal('right', false),
  up: () => arrowCrystal('up', true),
  down: () => arrowCrystal('down', true),
  undo: () => curvedArrow(false),
  redo: () => curvedArrow(true),

  refresh: () => `
    <g filter="url(#sh)">
      <!-- Twin faceted crystal aqua-emerald & sapphire orbital arrows -->
      <path d="M24 54 A42 42 0 0 1 98 34 L108 24 L112 58 L78 52 L88 43 A28 28 0 0 0 38 56 Z"
            fill="url(#crystalEmerald)" stroke="#126e3c" stroke-width="2.2" stroke-linejoin="round"/>
      <path d="M104 74 A42 42 0 0 1 30 94 L20 104 L16 70 L50 76 L40 85 A28 28 0 0 0 90 72 Z"
            fill="url(#crystalBlue)" stroke="#123e88" stroke-width="2.2" stroke-linejoin="round"/>
      <path d="M30 44 A36 36 0 0 1 92 34" fill="none" stroke="#ffffff" stroke-width="3" stroke-linecap="round" stroke-opacity="0.72"/>
      <path d="M98 84 A36 36 0 0 1 36 94" fill="none" stroke="#d4f6ff" stroke-width="2.8" stroke-linecap="round" stroke-opacity="0.65"/>
    </g>
  `,

  save: () => `
    <g filter="url(#sh)">
      <!-- Translucent sapphire-crystal 3.5" diskette with precision titanium shutter -->
      <path d="M14 18 C14 15 16 13 19 13 L96 13 L115 32 L115 110 C115 113 113 115 110 115 L19 115 C16 115 14 113 14 110 Z"
            fill="url(#crystalBlue)" stroke="#123c84" stroke-width="2.3" stroke-linejoin="round"/>
      <path d="M17 16 L94 16" stroke="#dcffff" stroke-width="2" stroke-opacity="0.8"/>
      <!-- Brushed liquid-chrome sliding shutter -->
      <rect x="33" y="13" width="60" height="39" rx="3" fill="url(#chromeV)" stroke="#445c80" stroke-width="2"/>
      <rect x="72" y="20" width="12" height="25" rx="2" fill="#123c84"/>
      <rect x="37" y="16" width="52" height="5" fill="#ffffff" fill-opacity="0.65"/>
      <!-- Crisp corporate ruled label with cyber-cyan header bar -->
      <rect x="26" y="66" width="76" height="48" rx="3" fill="url(#paperG)" stroke="#48648c" stroke-width="1.8"/>
      <rect x="27" y="67" width="74" height="10" rx="2" fill="url(#cyberCyan)"/>
      <g stroke="#9ab4d2" stroke-width="2.4" stroke-linecap="round">
        <line x1="36" y1="88" x2="92" y2="88"/><line x1="36" y1="100" x2="84" y2="100"/>
      </g>
    </g>
  `,

  new: () => `
    ${paperBase(20, 12, 76, 102, 20, 0)}
    <!-- Glowing 4-point cyber-angel crystal sparkle star -->
    <g filter="url(#glowCyan)">
      <path d="M94 58 L101 81 L124 88 L101 95 L94 118 L87 95 L64 88 L87 81 Z"
            fill="url(#cyberCyan)" stroke="#12428c" stroke-width="2" stroke-linejoin="round"/>
      <path d="M94 68 L98 84 L114 88 L98 92 L94 108 L90 92 L74 88 L90 84 Z" fill="#ffffff" fill-opacity="0.88"/>
    </g>
  `,

  copy: () => `
    ${paperBase(14, 12, 68, 84, 18, 3)}
    ${paperBase(46, 34, 68, 84, 18, 4)}
  `,

  paste: () => `
    <g filter="url(#sh)">
      <!-- Brushed-titanium executive clipboard -->
      <rect x="14" y="20" width="84" height="96" rx="8" fill="url(#titanium)" stroke="#384e70" stroke-width="2.2"/>
      <rect x="16.5" y="22.5" width="79" height="91" rx="6.5" fill="none" stroke="#dce8f8" stroke-width="1.6" stroke-opacity="0.65"/>
      <!-- Precision chrome spring clamp -->
      <rect x="36" y="10" width="40" height="22" rx="5" fill="url(#chromeV)" stroke="#40587c" stroke-width="2"/>
      <circle cx="56" cy="18" r="3.5" fill="#184a92"/>
      <!-- Crisp document clipped on right -->
      ${paperBase(48, 44, 68, 74, 16, 4)}
    </g>
  `,

  cut: () => `
    <g filter="url(#sh)">
      <!-- Precision brushed-steel shears with sapphire crystal grip rings -->
      <path d="M36 14 L82 82" stroke="#40587c" stroke-width="12" stroke-linecap="round"/>
      <path d="M36 14 L82 82" stroke="url(#chromeV)" stroke-width="8" stroke-linecap="round"/>
      <path d="M92 14 L46 82" stroke="#40587c" stroke-width="12" stroke-linecap="round"/>
      <path d="M92 14 L46 82" stroke="url(#chromeV)" stroke-width="8" stroke-linecap="round"/>
      <circle cx="64" cy="56" r="5" fill="#ffffff" stroke="#40587c" stroke-width="2"/>
      <circle cx="36" cy="96" r="18" fill="none" stroke="#123e88" stroke-width="12"/>
      <circle cx="36" cy="96" r="18" fill="none" stroke="url(#crystalBlue)" stroke-width="8.5"/>
      <circle cx="92" cy="96" r="18" fill="none" stroke="#123e88" stroke-width="12"/>
      <circle cx="92" cy="96" r="18" fill="none" stroke="url(#crystalBlue)" stroke-width="8.5"/>
    </g>
  `,

  rename: () => `
    <g filter="url(#sh)">
      <rect x="8" y="36" width="112" height="56" rx="7" fill="url(#paperG)" stroke="#2458a8" stroke-width="2.4"/>
      <rect x="18" y="48" width="54" height="32" rx="3" fill="url(#crystalBlue)" stroke="#144088" stroke-width="1.4"/>
      <rect x="19" y="49" width="52" height="14" rx="2" fill="url(#glassShine)" opacity="0.6"/>
      <path d="M86 24 L86 104 M74 24 L98 24 M74 104 L98 104" stroke="#183258" stroke-width="6.5" stroke-linecap="round"/>
    </g>
  `,

  drive: () => `
    <g filter="url(#sh)">
      <!-- 3D isometric machined-aluminum enterprise hard drive -->
      <path d="M26 32 L102 32 L118 66 L10 66 Z" fill="url(#chromeD)" stroke="#40587c" stroke-width="2.2" stroke-linejoin="round"/>
      <!-- Subtle recessed platter circle + corner bolts on top plate -->
      <ellipse cx="64" cy="48" rx="26" ry="9" fill="none" stroke="#7c96b8" stroke-width="1.8" stroke-opacity="0.7"/>
      <ellipse cx="64" cy="48" rx="8" ry="3" fill="url(#chromeV)" stroke="#526c92" stroke-width="1.2"/>
      <!-- Front brushed-chrome bezel -->
      <rect x="10" y="64" width="108" height="36" rx="6" fill="url(#chromeV)" stroke="#40587c" stroke-width="2.3"/>
      <line x1="14" y1="67" x2="114" y2="67" stroke="#ffffff" stroke-width="2.2" stroke-opacity="0.9"/>
      <!-- Dark aluminum drive bay slot + glowing cyber-cyan/emerald LED -->
      <rect x="20" y="76" width="66" height="12" rx="3" fill="url(#scrTerm)" stroke="#385074" stroke-width="1.6"/>
      <circle cx="101" cy="82" r="7" fill="url(#crystalEmerald)" stroke="#126e3c" stroke-width="1.6" filter="url(#glowMint)"/>
      <circle cx="99" cy="80" r="2.4" fill="#ffffff" fill-opacity="0.9"/>
    </g>
  `,

  usb: () => `
    <g filter="url(#sh)">
      <!-- Precision brushed-chrome USB connector -->
      <rect x="44" y="12" width="40" height="38" rx="3" fill="url(#chromeV)" stroke="#40587c" stroke-width="2.1"/>
      <rect x="51" y="22" width="9" height="13" rx="1.5" fill="#32486c"/>
      <rect x="68" y="22" width="9" height="13" rx="1.5" fill="#32486c"/>
      <!-- Sleek translucent sapphire-crystal USB casing -->
      <clipPath id="usbC"><rect x="34" y="46" width="60" height="70" rx="10"/></clipPath>
      <rect x="34" y="46" width="60" height="70" rx="10" fill="url(#crystalBlue)" stroke="#123c84" stroke-width="2.3"/>
      <g clip-path="url(#usbC)">
        <ellipse cx="64" cy="114" rx="28" ry="18" fill="url(#causticCyan)" filter="url(#blur4)"/>
        <rect x="36" y="48" width="56" height="30" rx="8" fill="url(#glassShine)"/>
      </g>
      <circle cx="64" cy="88" r="5" fill="#a8ffff" filter="url(#glowCyan)"/>
      <circle cx="64" cy="88" r="2.4" fill="#ffffff"/>
    </g>
  `,

  chip: () => {
    let pins = '';
    for (let i = 0; i < 4; i++) {
      const p = 32 + i * 21.3;
      pins += `<rect x="${p - 4}" y="8" width="8" height="112" rx="1.5" fill="url(#chromeV)" stroke="#445c80" stroke-width="1.4"/>`;
      pins += `<rect x="8" y="${p - 4}" width="112" height="8" rx="1.5" fill="url(#chromeV)" stroke="#445c80" stroke-width="1.4"/>`;
    }
    return `
      <g filter="url(#sh)">
        ${pins}
        <!-- Obsidian-sapphire ceramic processor package -->
        <rect x="22" y="22" width="84" height="84" rx="8" fill="url(#titanium)" stroke="#2c4264" stroke-width="2.3"/>
        <rect x="25" y="25" width="78" height="78" rx="6" fill="none" stroke="#e4f0fc" stroke-width="1.6" stroke-opacity="0.72"/>
        <!-- Glowing cyber-cyan crystal silicon core -->
        <rect x="40" y="40" width="48" height="48" rx="5" fill="url(#crystalBlue)" stroke="#123c84" stroke-width="2"/>
        <rect x="42" y="42" width="44" height="20" rx="3.5" fill="url(#glassShine)" opacity="0.75"/>
        <circle cx="64" cy="64" r="9" fill="#c8ffff" filter="url(#glowCyan)"/>
        <circle cx="33" cy="33" r="3.5" fill="#fff0a6"/>
      </g>
    `;
  },

  memory: () => {
    let pins = '';
    for (let i = 0; i < 8; i++) {
      const x = 16 + i * 12.6;
      pins += `<rect x="${x}" y="88" width="8" height="14" rx="1" fill="url(#crystalGold)" stroke="#8c5c10" stroke-width="1.2"/>`;
    }
    return `
      <g filter="url(#sh)">
        ${pins}
        <rect x="8" y="34" width="112" height="56" rx="5" fill="url(#crystalEmerald)" stroke="#12683a" stroke-width="2.3"/>
        <rect x="10" y="36" width="108" height="22" rx="3" fill="url(#glassShine)" opacity="0.45"/>
        <rect x="18" y="45" width="25" height="32" rx="3" fill="url(#scrTerm)" stroke="#385478" stroke-width="1.6"/>
        <rect x="51" y="45" width="25" height="32" rx="3" fill="url(#scrTerm)" stroke="#385478" stroke-width="1.6"/>
        <rect x="84" y="45" width="25" height="32" rx="3" fill="url(#scrTerm)" stroke="#385478" stroke-width="1.6"/>
        <line x1="21" y1="49" x2="40" y2="49" stroke="#a6c4e4" stroke-width="2" stroke-opacity="0.6"/>
        <line x1="54" y1="49" x2="73" y2="49" stroke="#a6c4e4" stroke-width="2" stroke-opacity="0.6"/>
        <line x1="87" y1="49" x2="106" y2="49" stroke="#a6c4e4" stroke-width="2" stroke-opacity="0.6"/>
      </g>
    `;
  },

  network: (small) => small ? `
    <g>
      <path d="M18 108 L110 108 M64 84 L64 108" stroke="#36527a" stroke-width="9" stroke-linecap="round"/>
      <rect x="20" y="14" width="88" height="72" rx="9" fill="url(#chromeD)" stroke="#36527a" stroke-width="3.5"/>
      <rect x="31" y="25" width="66" height="48" rx="3" fill="url(#crystalBlue)" stroke="#123e88" stroke-width="2.5"/>
      <rect x="32" y="26" width="64" height="22" fill="url(#glassShine)" opacity="0.7"/>
    </g>
  ` : `
    <g filter="url(#sh)">
      <!-- Glowing cyan-chrome network bus bar connecting twin monitors -->
      <path d="M24 112 L106 112 M44 96 L44 112 M84 74 L84 112" stroke="#3a567e" stroke-width="7" stroke-linecap="round"/>
      <path d="M24 112 L106 112" stroke="url(#cyberCyan)" stroke-width="3" stroke-linecap="round"/>
      <!-- Rear silver monitor -->
      <rect x="48" y="12" width="68" height="62" rx="7" fill="url(#chromeD)" stroke="#40587c" stroke-width="2.2"/>
      <rect x="56" y="20" width="52" height="42" rx="3" fill="url(#crystalBlue)" stroke="#123e88" stroke-width="1.8"/>
      <path d="M57 21 L107 21 L82 61 L57 61 Z" fill="url(#glassDiag)" opacity="0.6"/>
      <!-- Front silver monitor -->
      <rect x="10" y="42" width="70" height="62" rx="7" fill="url(#chromeD)" stroke="#40587c" stroke-width="2.3"/>
      <rect x="12.5" y="44.5" width="65" height="57" rx="5.5" fill="none" stroke="#ffffff" stroke-width="1.6" stroke-opacity="0.88"/>
      <rect x="18" y="50" width="54" height="42" rx="3" fill="url(#crystalBlue)" stroke="#123e88" stroke-width="1.8"/>
      <path d="M19 51 L71 51 L45 91 L19 91 Z" fill="url(#glassDiag)" opacity="0.65"/>
    </g>
  `,

  network_off: (small) => `
    ${ICONS.network(small)}
    ${crystalOrb(96, 94, 26, 'crystalRuby', 'causticRuby', '#8e1628', `
      <path d="M84 82 L108 106 M108 82 L84 106" stroke="#ffffff" stroke-width="8" stroke-linecap="round"/>
    `)}
  `,

  volume: () => `
    ${speakerMetallic()}
    <g fill="none" stroke-linecap="round">
      <path d="M84 44 A26 26 0 0 1 84 84" stroke="url(#crystalBlue)" stroke-width="7.5" filter="url(#glowCyan)"/>
      <path d="M98 32 A42 42 0 0 1 98 96" stroke="url(#crystalBlue)" stroke-width="7.5" opacity="0.88"/>
      <path d="M111 22 A56 56 0 0 1 111 106" stroke="url(#cyberCyan)" stroke-width="6.5" opacity="0.72"/>
    </g>
  `,

  volume_mute: () => `
    ${speakerMetallic()}
    <path d="M84 44 L116 84 M116 44 L84 84" stroke="#8e1628" stroke-width="14" stroke-linecap="round"/>
    <path d="M84 44 L116 84 M116 44 L84 84" stroke="url(#crystalRuby)" stroke-width="10" stroke-linecap="round"/>
  `,

  calculator: (small) => {
    let keys = '';
    if (small) {
      for (let r = 0; r < 2; r++) {
        for (let c = 0; c < 3; c++) {
          const x = 32 + c * 23, y = 58 + r * 24;
          const fill = c === 2 ? 'url(#crystalBlue)' : 'url(#chromeV)';
          keys += `<rect x="${x}" y="${y}" width="17" height="17" rx="3" fill="${fill}" stroke="#3e567a" stroke-width="2"/>`;
        }
      }
    } else {
      for (let r = 0; r < 4; r++) {
        for (let c = 0; c < 4; c++) {
          const x = 29 + c * 18, y = 56 + r * 14.5;
          const fill = (c === 3 && r === 3) ? 'url(#cyberCyan)' : (c === 3 ? 'url(#crystalBlue)' : 'url(#chromeV)');
          const edge = c === 3 ? '#144088' : '#587296';
          keys += `<rect x="${x}" y="${y}" width="14" height="10.5" rx="2.5" fill="${fill}" stroke="${edge}" stroke-width="1.3"/>`;
        }
      }
    }
    return `
      <g filter="url(#sh)">
        <rect x="18" y="8" width="92" height="112" rx="10" fill="url(#chromeD)" stroke="#40587c" stroke-width="2.3"/>
        <rect x="20.5" y="10.5" width="87" height="107" rx="8.5" fill="none" stroke="#ffffff" stroke-width="1.8" stroke-opacity="0.9"/>
        <rect x="29" y="20" width="70" height="26" rx="4" fill="url(#lcdGlass)" stroke="#3c6484" stroke-width="1.9"/>
        <rect x="30" y="21" width="68" height="11" rx="3" fill="url(#glassShine)" opacity="0.72"/>
        ${keys}
      </g>
    `;
  },

  keyboard: (small) => {
    let keys = '';
    if (small) {
      for (let r = 0; r < 2; r++) {
        for (let c = 0; c < 6; c++) {
          keys += `<rect x="${18 + c * 16}" y="${44 + r * 16}" width="11" height="11" rx="1.8" fill="#ffffff" stroke="#4c668c" stroke-width="1.6"/>`;
        }
      }
      keys += `<rect x="34" y="78" width="60" height="11" rx="2" fill="url(#crystalBlue)"/>`;
    } else {
      for (let r = 0; r < 3; r++) {
        for (let c = 0; c < 8; c++) {
          const x = 18 + c * 11.6 + (r % 2) * 3;
          keys += `<rect x="${x}" y="${43 + r * 13}" width="9" height="9.5" rx="1.8" fill="url(#paperG)" stroke="#6882a6" stroke-width="1.2"/>`;
        }
      }
      keys += `<rect x="36" y="83" width="56" height="9.5" rx="2" fill="url(#crystalBlueSoft)" stroke="#1a4a92" stroke-width="1.3"/>`;
    }
    return `
      <g filter="url(#sh)">
        <path d="M14 36 C14 32 17 30 21 30 L107 30 C111 30 114 32 114 36 L121 94 C121 98 118 101 114 101 L14 101 C10 101 7 98 7 94 Z"
              fill="url(#chromeD)" stroke="#40587c" stroke-width="2.3" stroke-linejoin="round"/>
        <line x1="18" y1="33" x2="110" y2="33" stroke="#ffffff" stroke-width="2" stroke-opacity="0.9"/>
        ${keys}
      </g>
    `;
  },

  clock: (small) => {
    let ticks = '';
    if (!small) {
      for (let i = 0; i < 12; i++) {
        const a = (i * Math.PI) / 6;
        const r1 = i % 3 === 0 ? 33 : 36;
        const r2 = 41;
        ticks += `<line x1="${64 + r1 * Math.cos(a)}" y1="${64 + r1 * Math.sin(a)}" x2="${64 + r2 * Math.cos(a)}" y2="${64 + r2 * Math.sin(a)}" stroke="${i % 3 === 0 ? '#2c4870' : '#7c96b8'}" stroke-width="${i % 3 === 0 ? 3 : 1.8}" stroke-linecap="round"/>`;
      }
    }
    return `
      <g filter="url(#sh)">
        <!-- Brushed-chrome luxury bezel ring -->
        <circle cx="64" cy="64" r="54" fill="url(#chromeD)" stroke="#40587c" stroke-width="2.3"/>
        <circle cx="64" cy="64" r="44" fill="url(#paperG)" stroke="#5c789e" stroke-width="2"/>
        <!-- Subtle inner glass shadow around top of dial -->
        <clipPath id="clkFace"><circle cx="64" cy="64" r="43"/></clipPath>
        <g clip-path="url(#clkFace)">
          <circle cx="64" cy="69" r="43" fill="none" stroke="#8aa8cc" stroke-width="6" stroke-opacity="0.28" filter="url(#blur2)"/>
          ${ticks}
          <!-- Blued-steel hands + glowing cyber-cyan sweep -->
          <line x1="64" y1="64" x2="64" y2="33" stroke="#183258" stroke-width="5.5" stroke-linecap="round"/>
          <line x1="64" y1="64" x2="88" y2="76" stroke="#1c64cf" stroke-width="4.5" stroke-linecap="round"/>
          <circle cx="64" cy="64" r="5.5" fill="url(#chromeV)" stroke="#183258" stroke-width="2"/>
          <!-- Domed crystal glass cover glare -->
          <ellipse cx="64" cy="40" rx="34" ry="20" fill="url(#glassShine)" opacity="0.72"/>
        </g>
        <circle cx="64" cy="64" r="52" fill="none" stroke="#ffffff" stroke-width="1.8" stroke-opacity="0.75"/>
      </g>
    `;
  },

  calendar: () => {
    let grid = '';
    for (let r = 0; r < 3; r++) {
      for (let c = 0; c < 4; c++) {
        const x = 26 + c * 20, y = 60 + r * 17;
        const hi = r === 1 && c === 2;
        grid += `<rect x="${x}" y="${y}" width="13" height="11" rx="2.5" fill="${hi ? 'url(#crystalBlue)' : '#c2d4ea'}" stroke="${hi ? '#123e88' : '#8ea6c6'}" stroke-width="1.2"/>`;
      }
    }
    return `
      <g filter="url(#sh)">
        <rect x="12" y="20" width="104" height="96" rx="8" fill="url(#paperG)" stroke="#4c6890" stroke-width="2.2"/>
        <clipPath id="calH"><path d="M13 27 C13 23 16 21 20 21 L108 21 C112 21 115 23 115 27 L115 50 L13 50 Z"/></clipPath>
        <path d="M13 27 C13 23 16 21 20 21 L108 21 C112 21 115 23 115 27 L115 50 L13 50 Z" fill="url(#crystalBlue)" stroke="#123e88" stroke-width="1.8"/>
        <g clip-path="url(#calH)"><rect x="13" y="21" width="102" height="14" fill="url(#glassShine)"/></g>
        <!-- Chrome wire binding coils -->
        <rect x="33" y="8" width="11" height="24" rx="5" fill="url(#chromeV)" stroke="#40587c" stroke-width="2"/>
        <rect x="84" y="8" width="11" height="24" rx="5" fill="url(#chromeV)" stroke="#40587c" stroke-width="2"/>
        ${grid}
      </g>
    `;
  },

  user: () => `
    <g filter="url(#sh)">
      <!-- Classic corporate Y2K / MSN / Crystal translucent angel-blue glass bust -->
      <clipPath id="uTorso">
        <path d="M18 114 C18 82 38 68 64 68 C90 68 110 82 110 114 C110 117 108 119 104 119 L24 119 C20 119 18 117 18 114 Z"/>
      </clipPath>
      <path d="M18 114 C18 82 38 68 64 68 C90 68 110 82 110 114 C110 117 108 119 104 119 L24 119 C20 119 18 117 18 114 Z"
            fill="url(#crystalBlue)" stroke="#123e88" stroke-width="2.3"/>
      <g clip-path="url(#uTorso)">
        <ellipse cx="64" cy="118" rx="42" ry="20" fill="url(#causticCyan)" filter="url(#blur4)"/>
        <ellipse cx="64" cy="84" rx="34" ry="15" fill="url(#glassShine)"/>
      </g>
      <clipPath id="uHead"><circle cx="64" cy="40" r="24"/></clipPath>
      <circle cx="64" cy="40" r="24" fill="url(#chromeD)" stroke="#40587c" stroke-width="2.3"/>
      <g clip-path="url(#uHead)">
        <ellipse cx="64" cy="58" rx="18" ry="10" fill="#bce8ff" fill-opacity="0.65" filter="url(#blur2)"/>
        <ellipse cx="64" cy="29" rx="17" ry="11" fill="url(#glassShine)"/>
      </g>
    </g>
  `,

  logout: () => `
    <g filter="url(#sh)">
      <rect x="12" y="12" width="64" height="104" rx="7" fill="url(#chromeD)" stroke="#40587c" stroke-width="2.2"/>
      <rect x="22" y="22" width="44" height="84" rx="3" fill="url(#scrTerm)" stroke="#1c3862" stroke-width="1.8"/>
      <path d="M120 64 L84 32 L84 50 L46 50 L46 78 L84 78 L84 96 Z"
            fill="url(#crystalEmerald)" stroke="#126e3c" stroke-width="2.3" stroke-linejoin="round"/>
      <path d="M48 52 L86 52 L86 36 L116 62 L48 62 Z" fill="url(#glassShine)" opacity="0.6"/>
    </g>
  `,

  lock: () => `
    <g filter="url(#sh)">
      <!-- Heavy machined brushed-chrome shackle -->
      <path d="M38 58 L38 40 C38 24 50 14 64 14 C78 14 90 24 90 40 L90 58"
            fill="none" stroke="#40587c" stroke-width="17" stroke-linecap="round"/>
      <path d="M38 58 L38 40 C38 24 50 14 64 14 C78 14 90 24 90 40 L90 58"
            fill="none" stroke="url(#chromeV)" stroke-width="12" stroke-linecap="round"/>
      <!-- Precision brushed-gold / titanium padlock body -->
      <clipPath id="lkC"><rect x="20" y="56" width="88" height="60" rx="9"/></clipPath>
      <rect x="20" y="56" width="88" height="60" rx="9" fill="url(#crystalGold)" stroke="#8c5a0c" stroke-width="2.3"/>
      <g clip-path="url(#lkC)">
        <ellipse cx="64" cy="116" rx="44" ry="20" fill="url(#causticGold)" filter="url(#blur4)"/>
        <rect x="22" y="58" width="84" height="24" rx="6" fill="url(#glassShine)" opacity="0.7"/>
      </g>
      <circle cx="64" cy="80" r="8" fill="#182a46"/>
      <path d="M60 82 L68 82 L70 102 L58 102 Z" fill="#182a46"/>
    </g>
  `,

  star: () => {
    const pts = [];
    for (let i = 0; i < 10; i++) {
      const a = (-90 + i * 36) * Math.PI / 180;
      const r = i % 2 === 0 ? 54 : 23;
      pts.push(`${(64 + r * Math.cos(a)).toFixed(1)},${(67 + r * Math.sin(a)).toFixed(1)}`);
    }
    const pStr = pts.join(' ');
    return `
      <g filter="url(#sh)">
        <clipPath id="stC"><polygon points="${pStr}"/></clipPath>
        <polygon points="${pStr}" fill="url(#crystalGold)" stroke="#925e0e" stroke-width="2.3" stroke-linejoin="round"/>
        <g clip-path="url(#stC)">
          <ellipse cx="64" cy="114" rx="44" ry="26" fill="url(#causticGold)" filter="url(#blur4)"/>
          <path d="M8 10 L120 10 L120 66 C88 74 44 58 8 68 Z" fill="url(#glassShine)"/>
        </g>
      </g>
    `;
  },

  play: () => `
    <g filter="url(#sh)">
      <clipPath id="plC"><path d="M28 16 C28 12 32 10 36 12 L108 58 C112 61 112 67 108 70 L36 116 C32 118 28 116 28 112 Z"/></clipPath>
      <path d="M28 16 C28 12 32 10 36 12 L108 58 C112 61 112 67 108 70 L36 116 C32 118 28 116 28 112 Z"
            fill="url(#crystalEmerald)" stroke="#126e3c" stroke-width="2.4" stroke-linejoin="round"/>
      <g clip-path="url(#plC)">
        <ellipse cx="64" cy="116" rx="46" ry="26" fill="url(#causticMint)" filter="url(#blur4)"/>
        <path d="M24 10 L114 10 L114 62 C82 70 48 56 24 64 Z" fill="url(#glassShine)"/>
      </g>
    </g>
  `,

  pause: () => `
    <g filter="url(#sh)">
      ${[26, 74].map((x, idx) => `
        <clipPath id="pa${idx}"><rect x="${x}" y="18" width="28" height="92" rx="7"/></clipPath>
        <rect x="${x}" y="18" width="28" height="92" rx="7" fill="url(#crystalBlue)" stroke="#123e88" stroke-width="2.4"/>
        <g clip-path="url(#pa${idx})">
          <ellipse cx="${x + 14}" cy="110" rx="18" ry="18" fill="url(#causticCyan)" filter="url(#blur4)"/>
          <rect x="${x + 2}" y="20" width="24" height="44" rx="5" fill="url(#glassShine)"/>
        </g>
      `).join('')}
    </g>
  `,

  stop: () => `
    <g filter="url(#sh)">
      <clipPath id="stpC"><rect x="22" y="22" width="84" height="84" rx="11"/></clipPath>
      <rect x="22" y="22" width="84" height="84" rx="11" fill="url(#crystalRuby)" stroke="#8e1628" stroke-width="2.4"/>
      <g clip-path="url(#stpC)">
        <ellipse cx="64" cy="108" rx="42" ry="22" fill="url(#causticRuby)" filter="url(#blur4)"/>
        <rect x="24" y="24" width="80" height="40" rx="8" fill="url(#glassShine)"/>
      </g>
    </g>
  `,

  next: () => `
    <g filter="url(#sh)">
      <path d="M14 22 L64 64 L14 106 Z M58 22 L102 64 L58 106 Z" fill="url(#crystalBlue)" stroke="#123e88" stroke-width="2.2" stroke-linejoin="round"/>
      <rect x="100" y="22" width="16" height="84" rx="4" fill="url(#crystalBlue)" stroke="#123e88" stroke-width="2.2"/>
      <rect x="14" y="22" width="102" height="40" fill="url(#glassShine)" opacity="0.42"/>
    </g>
  `,

  prev: () => `<g transform="translate(128 0) scale(-1 1)">${ICONS.next()}</g>`,
};

// --- BMP writer (32-bit BI_BITFIELDS BGRA, matching gen_icons.py) ----------

function writeBmp(outPath, width, height, rgba) {
  const headerSize = 108;
  const imgBytes = width * height * 4;
  const fileOffset = 14 + headerSize;
  const buf = Buffer.alloc(fileOffset + imgBytes);

  // BITMAPFILEHEADER
  buf.write('BM', 0, 'ascii');
  buf.writeUInt32LE(fileOffset + imgBytes, 2);
  buf.writeUInt32LE(fileOffset, 10);

  // BITMAPV4HEADER
  buf.writeUInt32LE(headerSize, 14);
  buf.writeInt32LE(width, 18);
  buf.writeInt32LE(height, 22); // bottom-up
  buf.writeUInt16LE(1, 26);
  buf.writeUInt16LE(32, 28);
  buf.writeUInt32LE(3, 30); // BI_BITFIELDS
  buf.writeUInt32LE(imgBytes, 34);
  buf.writeInt32LE(2835, 38);
  buf.writeInt32LE(2835, 42);
  buf.writeUInt32LE(0x00ff0000, 54); // R mask
  buf.writeUInt32LE(0x0000ff00, 58); // G mask
  buf.writeUInt32LE(0x000000ff, 62); // B mask
  buf.writeUInt32LE(0xff000000, 66); // A mask
  buf.write('BGRs', 70, 'ascii');

  let dst = fileOffset;
  for (let y = height - 1; y >= 0; y--) {
    for (let x = 0; x < width; x++) {
      const s = (y * width + x) * 4;
      const a = rgba[s + 3];
      if (a === 0) {
        buf.writeUInt32LE(0, dst);
      } else {
        buf[dst] = rgba[s + 2];     // B
        buf[dst + 1] = rgba[s + 1]; // G
        buf[dst + 2] = rgba[s];     // R
        buf[dst + 3] = a;           // A
      }
      dst += 4;
    }
  }

  if (!fs.existsSync(outPath) || !fs.readFileSync(outPath).equals(buf)) {
    fs.writeFileSync(outPath, buf);
  }
}

function buildSvg(name, size) {
  const small = size <= 16;
  let body = ICONS[name](small);
  if (small) {
    body = body.replaceAll('filter="url(#sh)"', '').replaceAll('filter="url(#shS)"', '');
  }
  return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 128 128">${DEFS}${body}</svg>`;
}

function main() {
  const outDir = process.argv[2];
  if (!outDir) {
    console.error('usage: draw_icons_svg.mjs <output-dir> [name ...]');
    process.exit(1);
  }
  fs.mkdirSync(outDir, { recursive: true });
  const names = process.argv.slice(3);
  const todo = names.length ? names : Object.keys(ICONS).sort();
  for (const name of todo) {
    if (!ICONS[name]) throw new Error(`Unknown icon: ${name}`);
    const sizes = LARGE.has(name) ? [16, 32, 48] : [16, 32];
    for (const sz of sizes) {
      const svg = buildSvg(name, sz);
      const rendered = new Resvg(svg, { fitTo: { mode: 'width', value: sz } }).render();
      const suffix = sz === 32 ? '' : `@${sz}`;
      writeBmp(path.join(outDir, `${name}${suffix}.bmp`), rendered.width, rendered.height, rendered.pixels);
    }
  }
  console.log(`draw_icons_svg.mjs: ${todo.length} Crystal SVG icons -> ${outDir}`);
}

main();
