// YOUR GAME: start here
//
// hud.js — everything over the canvas: the title and its rules, the score
// band (score and combo, the letters, the night and its rivals), YOU and the
// rivals' tags, the Pot's label, pop-ups where things
// happen, banners, the cut-in bars, the coach, pause and results. It is
// handed state and events by dom/game.js and knows nothing of the bridge.
//
// The coach: one line at the bottom that teaches the next thing the player
// has not done yet, by asking for it. Each line goes away for good once done.
//
// Words about the controls come in two: the keyboard's and a touch screen's
// (`both`). hud.css shows one or the other by the root's `touch` class.

const LETTERS = ['נ', 'ג', 'ה', 'פ'];

export const PHASE = { TITLE: 0, COUNTDOWN: 1, PLAYING: 2, OVER: 3, CLEARED: 4 };
export const TRACK = {
  VISIBLE: 1,
  SAFE: 2,
  WINDUP: 4,
  DIZZY: 8,
  DANGER: 16, // near the edge or the pot
  CHARGING: 32, // you
  SHOVING: 64, // a bully or heavy pressing you
  HEAVY: 128, // armored: only a charged ram moves it (the Golden Giant: a PERFECT one)
  BOSS: 256, // its name always shows
  SPINNING: 512, // a whirlwind coming: ram it now
  TEETER: 1024, // a boss on the lip: one more ram
  HATCHING: 2048, // a mini is coming
};
export const FEATURE = { POT: 1, BUMPERS: 2, WALLS: 4, RAMPS: 8 };

export const NIGHTS = 8;
export const MAX_LIVES = 5;
export const MAX_TRACKS = 16; // 0 is you, 1..9 rivals, 10..11 bosses, 12..15 minis

// By TYPE, as TRACK and KO_INFO send it. 0 is the player.
const TYPES = [
  { name: 'YOU', color: 'var(--you)' },
  { name: 'CHARGER', color: 'var(--red)' },
  { name: 'WANDERER', color: '#4fd6d2' },
  { name: 'HOUND', color: 'var(--orange)' },
  { name: 'BULLY', color: '#e8e2d6' },
  { name: 'HEAVY', color: 'var(--gold)' },
  { name: 'SPLITTER', color: '#7d8cff' },
  { name: 'TWIN', color: '#7d8cff' },
  { name: 'DODGER', color: '#bfe8ff' },
  { name: 'PRISM', color: '#e59cff' },
  { name: 'LITTLE ONE', color: '#b9c2ff' },
  // The bosses, from TYPE_BOSS (bosses.c), one a night.
  { name: 'BIG TOP', color: '#4fd6d2' },
  { name: 'ICE SKATER', color: '#bfe8ff' },
  { name: 'MOTHER STAR', color: '#7d8cff' },
  { name: 'THE BULL', color: 'var(--red)' },
  { name: 'GOLDEN GIANT', color: 'var(--gold)' },
  { name: 'THE WHIRLWIND', color: '#b5c46a' },
  { name: 'HOUND BROTHER', color: 'var(--orange)' },
  { name: 'GRAND DREIDEL', color: '#e59cff' },
];
export const TYPE_BOSS = 11;
const TYPE_GOLDEN = TYPE_BOSS + 4;
// Each boss's one line: how to beat it.
export const BOSS_HINTS = [
  'A giant. Ram it again and again, right off the edge',
  'It dodges a charge it sees. Charge, let it jump, then ram it',
  'It hatches little ones. Ram her toward the edge',
  'Its ram runs to the edge. Stand by the edge and step aside',
  'Only a PERFECT ram moves it: let go when it turns gold',
  'Ram it while it spins up, or be blown away',
  'Two of them, taking turns. Dodge one, ram the other',
  'The last boss: it hatches, then rams, then whirls',
];
const typeOf = (type) => TYPES[type] ?? TYPES[2];
export const typeName = (type) => typeOf(type).name;
const rival = (type) => `<b style="color:${TYPES[type].color}">${TYPES[type].name}</b>`;

// The night intro's second line: what is new tonight (design.md's table).
const NIGHT_COPY = [
  '',
  'Three rivals, one table. Ram them off',
  `New: the ${rival(4)}. It shoves you toward the edge`,
  `<b class="dd-gold">The Pot</b> opens · New: ${rival(6)}. A charged ram splits it`,
  `The bumpers ride round the Pot · New: ${rival(8)}. It sidesteps a charge`,
  `Ramps rise · New: ${rival(5)}. Only a full charge moves it`,
  `The bumpers sink · New: ${rival(9)}. A faster, meaner Charger`,
  'The bumpers are back',
  'The last night. Light the last candle',
];
const FEATURE_NAMES = [
  [FEATURE.POT, 'the Pot'],
  [FEATURE.BUMPERS, 'bumpers'],
  [FEATURE.WALLS, 'walls'],
  [FEATURE.RAMPS, 'ramps'],
];

// ×2 is plain, ×5 is on fire.
const COMBO_COLORS = ['', '', 'var(--cream)', 'var(--gold)', 'var(--orange)', 'var(--red)'];

// Keyboard words, then touch-screen words: one shows (see hud.css, .dd.touch).
const both = (keys, touch) => `<span class="dd-kb">${keys}</span><span class="dd-tc">${touch}</span>`;

const LESSONS = [
  {
    id: 'move',
    html: both(
      'You are <b class="dd-you">BLUE</b>. Move with <span class="dd-key">W A S D</span> or the arrows',
      'You are <b class="dd-you">BLUE</b>. Drag the <b>MOVE</b> stick, bottom left',
    ),
  },
  {
    id: 'charge',
    html: both(
      '<span class="dd-key">HOLD SPACE</span> or the mouse to charge, release to <b>RAM</b>',
      '<b>Hold RAM</b> to charge, let go to <b>RAM</b>',
    ),
  },
  // The ram goes where you steer, not at whoever is nearest.
  {
    id: 'aim',
    html: both(
      '<b>Aim</b> while you charge: the arrow shows where your ram goes',
      '<b>Aim</b> with the stick while you hold RAM: the arrow shows where you go',
    ),
    info: true,
  },
  { id: 'knockout', html: 'A charged ram launches them. <b class="dd-gold">Ram one off the edge: +100</b>' },
  // Nothing to do here but read it: it counts as taken once it has been seen.
  { id: 'cliff', html: '<b class="dd-red">Careful:</b> the edge is a cliff. You can fall off too', info: true },
  {
    id: 'perfect',
    html: 'Let go the moment it turns <b class="dd-gold">GOLD</b>: a <b class="dd-gold">PERFECT</b> ram. Wait too long and it weakens',
  },
  { id: 'combo', html: 'Knock them off back to back for a <b class="dd-gold">COMBO</b>, up to ×5' },
  { id: 'letter', html: 'Collect the glowing <b class="dd-gold">letters</b>. All four start MIRACLE SPIN' },
];
// A lesson not yet taken gives way to the next after this long.
const LESSON_SECONDS = 9;
// How long a lesson that only tells something stays up.
const INFO_SECONDS = 6;

// Rival names show for this long at the start of each night.
const INTRO_SECONDS = 3;
// How close (in screen heights) you must be for a Heavy to say it needs a charge.
const HEAVY_NEAR = 0.2;
// A tag's gap above the handle's top it is anchored to (the game sends that
// point: view.c send_tracks), in --u; YOU's arrow hangs below its tag.
const TAG_GAP = 5;
const YOU_ARROW = 7;
// How far a tag keeps from the top band and the screen's sides, in --u.
const TAG_MARGIN = 6;
// Pop-ups keep clear of each other, the banner, the candles, the tags and
// the top band (#placePop). A pop rises as it fades (hud.css, dd-pop): over
// its life it covers from half its height below where it starts to this many
// of its heights above.
const POP_RISE = 1.5;
// How far apart pop-ups and what they avoid keep, in --u.
const POP_GAP = 4;
// Where a pop-up may be, as a share of the screen (its middle).
const POP_X = [0.09, 0.91];
const POP_Y = [0.17, 0.83];
// A tag stepping aside keeps last frame's way (sideways or up) unless the
// other is shorter by more than this, in --u.
const TAG_DODGE_STICK = 24;
// Rival pips past this many are not drawn (the caption still counts them).
const MAX_PIPS = 40;
// The key the pause screen offers for resuming, fullscreen or not: P resumes
// AND takes the page fullscreen again (game.js keyEntersPlay), as RESUME
// does. Not Escape, which also resumes but can never go fullscreen (the
// browser keeps it for leaving fullscreen and does not count it as a gesture).
export const RESUME_KEY = 'P';

// Four corner brackets: outward to go fullscreen, inward to leave it
// (hud.css shows one or the other from the button's aria-pressed).
const FULLSCREEN_SVG =
  '<svg class="dd-fs-enter" viewBox="0 0 24 24" aria-hidden="true"><path d="M3 9V3h6M15 3h6v6M21 15v6h-6M9 21H3v-6"/></svg>' +
  '<svg class="dd-fs-leave" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 3v6H3M21 9h-6V3M15 21v-6h6M3 15h6v6"/></svg>';

// Sliders: Settings.
const GEAR_SVG =
  '<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 7h9M17 7h3M4 17h3M11 17h9"/>' +
  '<circle cx="15" cy="7" r="2.2"/><circle cx="9" cy="17" r="2.2"/></svg>';

const DREIDEL_SVG =
  '<svg viewBox="0 0 28 38" aria-hidden="true"><path d="M12 1h4v9h-4zM3 11h22v15L14 37 3 26z"/></svg>';

function el(tag, cls, parent, html) {
  const node = document.createElement(tag);
  if (cls) node.className = cls;
  if (html !== undefined) node.innerHTML = html; // only ever this file's own strings
  parent?.append(node);
  return node;
}

function restartAnimation(node, cls) {
  node.classList.remove(cls);
  void node.offsetWidth; // so that the same class animates again
  node.classList.add(cls);
}

function setText(node, text) {
  if (node.textContent !== text) node.textContent = text;
}

const clamp01 = (value) => Math.max(0, Math.min(1, value));

export class Hud {
  // actions: start, resume, restart, quit, toggleSound, settings,
  // settingsAnywhere (pauses a round first), peek (hide the pause menu),
  // learn(id)
  #actions;
  #root;
  #game;
  #title;
  #howTo;
  #pause;
  #results;
  #score;
  #best;
  #combo;
  #comboValue;
  #comboFill;
  #night;
  #nightValue;
  #nightOf;
  #pips;
  #pipGrid;
  #pipCaption;
  #pipTotal = -1;
  #set;
  #slots;
  #collect;
  #goal;
  #miracle;
  #miracleText;
  #miracleFill;
  #lives;
  #ram;
  #ramFill;
  #ramText;
  #coach;
  #coachSeen = null; // when #renderCoach last ran
  #countdown;
  #introNight;
  #introSub;
  #count;
  #tags = [];
  #band = []; // the top band's boxes: tags stay below them
  #bandAt = -Infinity; // when #bandBottom was measured
  #bandBottom = 0;
  #unit = 1; // px per --u
  #aim;
  #aimLine;
  #aimHead;
  #aimRing;
  #pot;
  #banner = null;
  #bannerBox = null; // where the banner is, while it is up: {left, right, top, bottom, until}
  #candles = null;
  #candlesBox = null;
  #pops = []; // the pop-ups up now: {node, box, w, h, until}
  #unplaced = []; // pop-ups made this frame, not yet measured and placed (#placeNewPops)
  #tagBoxes = []; // the tags as last drawn, for the pop-ups to keep off
  #soundButtons = [];
  #muteNote;
  #pauseTip;
  #peekChip;
  #rotate;
  #peeking = false;
  #fullscreen = false;
  #final = {};
  #learned;
  #touch = false;
  #lesson = null;
  #lessonSince = 0;
  #skipped = new Set();

  constructor(actions, learned) {
    this.#actions = actions;
    this.#learned = learned;
    this.#root = el('div', 'dd', document.body);
    // Under everything else: the HUD stays readable over them.
    el('div', 'dd-bar top', this.#root);
    el('div', 'dd-bar bottom', this.#root);
    this.#buildGame();
    this.#buildTitle();
    this.#buildPause();
    this.#buildResults();
    this.#buildGear();
    this.#buildFullscreen();
    // A phone held upright: turn it (hud.css shows this only then). Where a
    // tap can turn the game for the player, a button (setRotate).
    this.#rotate = el('div', 'dd-rotate', this.#root);
    this.setRotate('passive');
  }

  // The "turn your phone sideways" screen (play-fullscreen.js rotateOffer):
  // 'passive' words, 'offered' a button that rotates (the `rotate` action:
  // fullscreen, then the landscape lock; it starts nothing), 'refused' words
  // saying why turning is up to the player.
  setRotate(mode) {
    const small = {
      offered: 'or tap to rotate',
      refused: '(rotation lock may be on)',
    }[mode] ?? 'The table needs the width';
    const node = el(mode === 'offered' ? 'button' : 'div', mode === 'offered' ? 'dd-rotate-tap' : '');
    el('b', '', node, 'Turn your phone sideways');
    el('small', '', node).textContent = small;
    if (mode === 'offered') {
      node.type = 'button';
      node.setAttribute('aria-label', 'Turn your phone sideways, or tap to rotate');
      node.addEventListener('click', () => {
        node.blur();
        this.#actions.rotate?.();
      });
    }
    this.#rotate.replaceChildren(node);
  }

  // Where dom/game/touch.js puts the on-screen controls: in play only, over
  // the rest of the HUD, under pause and the results.
  get touchLayer() {
    return this.#game;
  }

  setTouch(on) {
    this.#touch = on;
    this.#root.classList.toggle('touch', on);
  }

  // Settings, beside Fullscreen on every screen: in a round it pauses first.
  #buildGear() {
    const button = el('button', 'dd-fullscreen dd-gear', this.#root, GEAR_SVG);
    button.type = 'button';
    button.title = 'Settings';
    button.setAttribute('aria-label', 'Settings');
    button.addEventListener('click', () => {
      button.blur();
      this.#actions.settingsAnywhere();
    });
  }

  // The bottom-right corner, on every screen (title, play, pause, results).
  // dom/game.js hands it to the kit (runtime/kit/fullscreen.js), which makes
  // it toggle the browser's fullscreen and keeps its aria-pressed in step.
  #buildFullscreen() {
    const button = el('button', 'dd-fullscreen', this.#root, FULLSCREEN_SVG);
    button.type = 'button';
    button.title = 'Fullscreen (F)';
    button.setAttribute('aria-label', 'Fullscreen');
    // The keys belong to the game again, not to this button.
    button.addEventListener('click', () => button.blur());
    this.fullscreenButton = button;
  }

  #button(parent, html, action, primary = false) {
    const button = el('button', `dd-button${primary ? ' primary' : ''}`, parent, html);
    button.type = 'button';
    button.addEventListener('click', () => {
      // The keys belong to the game again, not to this button.
      button.blur();
      this.#actions[action]();
    });
    return button;
  }

  #buildGame() {
    const game = (this.#game = el('div', 'dd-play', this.#root));

    // Your ram's aim while it charges, whatever it is aimed with: from your
    // dreidel to where the ram would carry (the game works it out, rival
    // pull included). It grows with the charge; a ring where a rival
    // pulled the aim onto itself.
    const svg = (tag) => document.createElementNS('http://www.w3.org/2000/svg', tag);
    this.#aim = svg('svg');
    this.#aim.setAttribute('class', 'dd-aim');
    this.#aimLine = svg('line');
    this.#aimLine.setAttribute('stroke', 'currentColor');
    this.#aimLine.setAttribute('stroke-width', '7');
    this.#aimLine.setAttribute('stroke-linecap', 'round');
    this.#aimLine.setAttribute('stroke-dasharray', '1 15');
    this.#aimHead = svg('polygon');
    this.#aimHead.setAttribute('points', '16,0 -6,-12 -6,12');
    this.#aimHead.setAttribute('fill', 'currentColor');
    this.#aimRing = svg('circle');
    this.#aimRing.setAttribute('r', '22');
    this.#aimRing.setAttribute('fill', 'none');
    this.#aimRing.setAttribute('stroke', 'currentColor');
    this.#aimRing.setAttribute('stroke-width', '3');
    this.#aim.append(this.#aimLine, this.#aimHead, this.#aimRing);
    this.#aim.style.display = 'none';
    game.append(this.#aim);

    // On the board, so under the tags.
    this.#pot = el('div', 'dd-pot', game);
    el('b', '', this.#pot, 'POT');
    this.#pot.hidden = true;

    // The player's tag last, so it is on top. A rival's tag takes its
    // colour from whatever type holds that slot now.
    for (let who = MAX_TRACKS - 1; who >= 0; who--) {
      const tag = el('div', `dd-tag${who === 0 ? ' is-you' : ''}`, game);
      tag.hidden = true;
      const inner = el('div', '', tag);
      const meter = who === 0 ? el('b', '', el('i', '', inner)) : null;
      const label = el('em', '', inner);
      this.#tags[who] = { tag, label, meter, type: -1 };
    }

    const score = el('div', 'dd-score', game);
    this.#band.push(score);
    const heading = el('div', 'dd-label', score, 'SCORE');
    this.#best = el('span', 'dd-best', heading);
    this.#score = el('div', 'dd-value dd-number', score, '0');

    this.#combo = el('div', 'dd-combo', game);
    const comboLine = el('div', '', this.#combo);
    this.#comboValue = el('span', 'dd-number', comboLine);
    el('small', '', comboLine, 'COMBO');
    this.#comboFill = el('i', '', el('div', 'dd-combo-bar', this.#combo));
    this.#combo.hidden = true;

    this.#set = el('div', 'dd-set', game);
    this.#collect = el('div', 'dd-slots', this.#set);
    this.#slots = LETTERS.map((letter) => el('span', 'dd-slot dd-glyph', this.#collect, letter));
    this.#goal = el('div', 'dd-goal', this.#set, 'MIRACLE SPIN<small>collect all four</small>');
    this.#miracle = el('div', '', this.#set);
    this.#miracle.style.width = '100%';
    this.#miracle.style.textAlign = 'center';
    this.#miracleText = el('div', 'dd-miracle-text', this.#miracle);
    el('div', 'dd-miracle-rule', this.#miracle, 'Unstoppable · every touch rams · knockouts ×2');
    this.#miracleFill = el('i', '', el('div', 'dd-miracle-bar', this.#miracle));
    this.#miracle.hidden = true;

    // Top right: the night, and a pip for each rival still to knock out.
    this.#night = el('div', 'dd-night', game);
    this.#pips = el('div', 'dd-pips', this.#night);
    this.#pipGrid = el('div', 'dd-pip-grid', this.#pips);
    this.#pipCaption = el('small', '', this.#pips);
    const nightText = el('div', '', this.#night);
    el('div', 'dd-label', nightText, 'NIGHT');
    const value = el('div', 'dd-value', nightText);
    this.#nightValue = el('span', 'dd-number', value, '1');
    this.#nightOf = el('small', '', value, `of ${NIGHTS}`);

    this.#lives = el('div', 'dd-lives', game, DREIDEL_SVG.repeat(MAX_LIVES));
    this.#ram = el('div', 'dd-ram', game);
    this.#ramFill = el('i', '', this.#ram);
    const ramLine = el('span', '', this.#ram);
    el('span', 'dd-key', ramLine, 'HOLD SPACE');
    this.#ramText = el('b', '', ramLine, 'RAM READY');
    this.#coach = el('div', 'dd-coach', game);
    this.#muteNote = el('div', 'dd-mute', game);

    this.#countdown = el('div', 'dd-countdown', game);
    this.#introNight = el('div', 'dd-intro-night', this.#countdown);
    this.#count = el('div', 'dd-count dd-number', this.#countdown);
    this.#introSub = el('div', 'dd-intro-sub', this.#countdown);
  }

  // The title keeps to a line under the logo (2026-12-04: the camera's view
  // of the table is the draw, and the coach teaches each control in play as
  // it is needed). The whole of the rules is one tap away, in How to play.
  #buildTitle() {
    const title = (this.#title = el('div', 'dd-title', this.#root));
    el('h1', 'dd-logo', title, 'Dreidel<span>Derby</span>');
    el('p', 'dd-sub', title, 'EIGHT NIGHTS · SPIN · RAM · SURVIVE');
    el('p', 'dd-goal', title, 'You are <b class="dd-you">blue</b>. Ram every rival off the table.');
    const row = el('div', 'dd-buttons', title);
    this.#button(row, `PLAY ${both('<span class="dd-key">SPACE</span>', '')}`, 'start', true);
    const how = el('button', 'dd-button', row, 'How to play');
    how.type = 'button';
    how.addEventListener('click', () => {
      how.blur();
      this.#howTo.hidden = false;
    });
    this.#soundButtons.push(this.#button(row, '', 'toggleSound'));
    this.#buildHowTo();
  }

  // How to play: the rules in full, over the title.
  #buildHowTo() {
    const key = (text) => `<span class="dd-key">${text}</span>`;
    const shade = (this.#howTo = el('div', 'dd-shade dd-howto', this.#root));
    shade.hidden = true;
    const card = el('div', 'dd-card', shade);
    el('h2', '', card, 'HOW TO PLAY');
    el(
      'dl',
      'dd-rules',
      card,
      `<dt><span class="dd-dot you"></span></dt><dd>You are the <b class="dd-you">blue</b> dreidel. Clear the table eight nights running</dd>
       <dt>${both(key('W A S D'), key('STICK'))}</dt><dd>${both('Move', 'Move with the stick, <b>bottom left</b>')}. <b class="dd-red">The edge is a cliff</b>, for you too</dd>
       <dt>${both(key('HOLD SPACE'), key('HOLD RAM'))}</dt><dd><b>Charge,</b> ${both('release', 'let go')} to <b>RAM.</b> Let go on <b class="dd-gold">gold</b> for a PERFECT ram</dd>
       <dt class="dd-kb">${key('MOUSE')}</dt><dd class="dd-kb">Or hold the button: it rams <b>where you point</b></dd>
       <dt><span class="dd-dot boss"></span></dt><dd>Every night ends with a <b class="dd-red">BOSS</b>. Ram it again and again, off the edge</dd>
       <dt><span class="dd-glyph">${LETTERS.join('')}</span></dt><dd>All four letters: <b class="dd-gold">Miracle Spin</b>, 8 seconds unstoppable</dd>`,
    );
    el(
      'p',
      'dd-title-keys',
      card,
      both('C camera · right-drag to turn · M sound · F fullscreen · Esc pause', 'Best with a keyboard, on a computer'),
    );
    const row = el('div', 'dd-buttons', card);
    const close = el('button', 'dd-button primary', row, 'Got it');
    close.type = 'button';
    close.addEventListener('click', () => {
      close.blur();
      shade.hidden = true;
    });
    shade.addEventListener('click', (event) => {
      if (event.target === shade) shade.hidden = true;
    });
  }

  #buildPause() {
    this.#pause = el('div', 'dd-shade', this.#root);
    const card = el('div', 'dd-card', this.#pause);
    el('h2', '', card, 'PAUSED');
    this.#pauseTip = el('p', 'dd-tip', card);
    this.#renderPauseTip();
    const main = el('div', 'dd-buttons', card);
    this.#button(main, 'RESUME', 'resume', true);
    const more = el('div', 'dd-buttons', card);
    this.#button(more, 'Restart', 'restart');
    this.#button(more, 'Quit to title', 'quit');
    this.#soundButtons.push(this.#button(more, '', 'toggleSound'));
    this.#button(more, 'Settings', 'settings');
    this.#button(more, `Hide menu ${both('<span class="dd-key">H</span>', '')}`, 'peek');
    this.#pause.hidden = true;
    // With the menu hidden, a paused frame is a still picture (the scene's
    // own clock stops with the game): only this chip stays, to bring it back.
    const chip = (this.#peekChip = el('button', 'dd-peek', this.#root));
    chip.type = 'button';
    chip.addEventListener('click', () => {
      chip.blur();
      this.setPeek(false);
    });
    this.#renderPeekChip();
  }

  // Hides everything but the picture while paused (the pause menu's "Hide
  // menu", or H). Resuming, or the chip, brings it back.
  setPeek(on) {
    this.#peeking = on;
    this.#root.classList.toggle('peek', on);
    // The page's own bits outside the HUD (the About button under ?dev, the
    // resolution advice) step aside too.
    document.body.classList.toggle('dd-peeking', on);
  }

  get peeking() {
    return this.#peeking;
  }

  #renderPeekChip() {
    const key = (text) => `<span class="dd-key">${text}</span>`;
    this.#peekChip.innerHTML = both(
      `PAUSED · ${key('H')} menu · ${key(RESUME_KEY)} resume · ${key('C')} camera · right-drag turns`,
      'PAUSED · tap for the menu',
    );
  }

  #buildResults() {
    this.#results = el('div', 'dd-shade', this.#root);
    const card = el('div', 'dd-card', this.#results);
    const f = this.#final;
    f.heading = el('h2', '', card);
    f.reached = el('div', 'dd-reached', card);
    f.score = el('div', 'dd-final dd-number', card);
    f.record = el('div', 'dd-record', card);
    const stats = el('div', 'dd-stats', card);
    const stat = (label) => {
      const box = el('div', '', stats);
      const value = el('span', 'dd-number', box);
      el('small', '', box, label);
      return value;
    };
    f.night = stat('NIGHT');
    f.knockouts = stat('KNOCKOUTS');
    f.combo = stat('BEST COMBO');
    f.miracles = stat('MIRACLE SPINS');
    f.bosses = stat('BOSSES');
    f.tip = el('p', 'dd-tip', card);
    const row = el('div', 'dd-buttons', card);
    // On the victory screen the game takes Enter as "go on into the ninth night".
    f.primary = this.#button(row, '', 'start', true);
    f.restart = this.#button(row, 'Restart', 'restart');
    this.#button(row, 'Title', 'quit');
    this.#results.hidden = true;
  }

  // ── Continuous state ─────────────────────────────────────────────────────

  // Once a frame, with game.js's state.
  render(s, now) {
    const title = s.phase === PHASE.TITLE;
    const over = s.phase === PHASE.OVER;
    const interlude = s.phase === PHASE.CLEARED;
    this.#title.hidden = !title || !s.up;
    if (this.#title.hidden) this.#howTo.hidden = true;
    this.#game.hidden = title || over || !s.up;
    this.#pause.hidden = !s.paused;
    if (this.#peeking && !s.paused) this.setPeek(false);
    this.#results.hidden = !over || !s.up || !s.result;
    this.#root.classList.toggle('cutin', s.cutin && s.up);
    this.#root.classList.toggle('in-play', !title && !over && s.up && !s.paused);
    if (title || over || !s.up) return;

    // Between nights, and in a cut-in, the board is the show.
    this.#game.classList.toggle('interlude', interlude);
    this.#game.classList.toggle('cutin', s.cutin);

    setText(this.#score, String(s.shownScore));
    setText(this.#best, s.best > 0 ? `BEST ${s.best}` : '');
    this.#renderCombo(s);
    this.#renderNight(s);

    const miracle = s.miracle > 0;
    this.#set.classList.toggle('miracle', miracle);
    this.#collect.hidden = miracle;
    this.#goal.hidden = miracle;
    this.#miracle.hidden = !miracle;
    if (miracle) {
      setText(this.#miracleText, `MIRACLE SPIN ${s.miracle.toFixed(1)}`);
      this.#miracleFill.style.transform = `scaleX(${Math.min(1, s.miracle / 8)})`;
    } else {
      this.#slots.forEach((slot, i) => slot.classList.toggle('on', (s.bits & (1 << i)) !== 0));
    }

    // Five for the whole run: lost ones stay as empty slots.
    [...this.#lives.children].forEach((icon, i) => {
      icon.classList.toggle('gone', i >= s.lives);
    });

    this.#renderRam(s);

    this.#countdown.hidden = s.phase !== PHASE.COUNTDOWN;
    if (!this.#countdown.hidden) setText(this.#count, String(Math.max(1, Math.ceil(s.timer))));

    // Fullscreen keeps Escape for itself (it leaves fullscreen), so P pauses.
    const pause = this.#fullscreen ? 'P' : 'Esc';
    setText(
      this.#muteNote,
      s.muted
        ? `Sound off · M   ${pause}: pause/settings · C: camera`
        : `${pause}: pause/settings · C: camera · M: sound · F: fullscreen`,
    );
    this.#renderCoach(s, now);
    this.#renderTags(s);
    this.#renderPot(s);
  }

  #renderCombo(s) {
    const shown = s.combo > 1;
    this.#combo.hidden = !shown;
    if (!shown) return;
    setText(this.#comboValue, `×${s.combo}`);
    this.#combo.style.setProperty('--combo', COMBO_COLORS[Math.min(5, s.combo)]);
    this.#comboFill.style.transform = `scaleX(${clamp01(s.comboLeft)})`;
  }

  #renderNight(s) {
    setText(this.#nightValue, String(s.night));
    this.#nightOf.hidden = s.night > NIGHTS;
    const total = Math.max(0, s.rivalsTotal);
    this.#pips.hidden = total === 0;
    if (total !== this.#pipTotal) {
      this.#pipTotal = total;
      const drawn = Math.min(total, MAX_PIPS);
      // One row for a small night, up to three for a big one.
      const rows = drawn <= 6 ? 1 : drawn <= 14 ? 2 : 3;
      this.#pipGrid.style.gridTemplateColumns = `repeat(${Math.max(1, Math.ceil(drawn / rows))}, auto)`;
      this.#pipGrid.replaceChildren(...Array.from({ length: drawn }, () => el('i')));
    }
    // Filled = still to knock out; they empty from the right.
    [...this.#pipGrid.children].forEach((pip, i) => pip.classList.toggle('on', i < s.rivalsLeft));
    // The last pip is the boss's (two, for the Hound Brothers).
    const pips = [...this.#pipGrid.children];
    const bosses = s.night % 8 === 7 ? 2 : 1;
    pips.forEach((pip, i) => pip.classList.toggle('boss', i >= pips.length - bosses));
    setText(this.#pipCaption, s.boss >= 0 ? 'BOSS!' : `${Math.max(0, s.rivalsLeft)} LEFT`);
    this.#pipCaption.classList.toggle('boss', s.boss >= 0);
  }

  #renderRam(s) {
    const charging = s.charge >= 0;
    const full = charging && s.charge >= 0.999;
    // Past 1 the charge is held at full, toward the fizzle at 2. From 1 to
    // 1.4 is the PERFECT window (PERFECT_SECONDS); after it the ram weakens.
    const straining = charging && s.charge >= 1.4;
    const ready = s.ram >= 0.999;
    this.#ram.classList.toggle('charging', charging);
    this.#ram.classList.toggle('full', full);
    this.#ram.classList.toggle('straining', straining);
    this.#ram.classList.toggle('ready', ready && !charging);
    this.#ramFill.style.transform = `scaleX(${clamp01(charging ? s.charge : s.ram)})`;
    let text = ready ? 'RAM READY' : 'RAM RESETTING';
    if (straining) text = 'TOO LONG · WEAKER';
    else if (full) text = 'NOW! PERFECT';
    else if (charging) text = 'CHARGING · LET GO TO RAM';
    setText(this.#ramText, text);
  }

  #renderCoach(s, now) {
    const since = this.#coachSeen ?? now;
    this.#coachSeen = now;
    const inRound = s.phase === PHASE.PLAYING || s.phase === PHASE.COUNTDOWN;
    if (s.paused || !inRound || s.miracle > 0 || s.cutin) {
      // A lesson's time runs only while it is on screen.
      this.#lessonSince += now - since;
      this.#coach.hidden = true;
      return;
    }
    const open = (lesson) => !this.#learned.has(lesson.id);
    let next;
    if (s.phase === PHASE.COUNTDOWN) {
      next = LESSONS.slice(0, 1).find(open);
    } else {
      next = LESSONS.find((lesson) => open(lesson) && !this.#skipped.has(lesson.id));
    }
    if (next?.id !== this.#lesson) {
      this.#lesson = next?.id ?? null;
      this.#lessonSince = now;
      if (next) this.#coach.innerHTML = next.html;
    } else if (next?.info && now - this.#lessonSince > INFO_SECONDS * 1000) {
      this.#actions.learn(next.id);
    } else if (next && next.id !== 'move' && now - this.#lessonSince > LESSON_SECONDS * 1000) {
      this.#skipped.add(next.id);
    }
    this.#coach.hidden = !next;
  }

  // Where the top band ends (score, letters, night), and the size of --u,
  // measured now and then rather than every frame.
  #measureBand(now) {
    if (now - this.#bandAt < 500) return;
    this.#bandAt = now;
    const setBox = this.#set.getBoundingClientRect();
    if (setBox.height > 0) this.#unit = setBox.height / 82; // .dd-set is 82 --u tall (hud.css)
    let bottom = setBox.bottom;
    for (const box of [...this.#band, this.#night]) bottom = Math.max(bottom, box.getBoundingClientRect().bottom);
    this.#bandBottom = bottom;
  }

  #renderTags(s) {
    const { innerWidth: width, innerHeight: height } = window;
    const toScreen = (track) => [((track.x + 1) / 2) * width, ((1 - track.y) / 2) * height];
    this.#measureBand(performance.now());
    const u = this.#unit;
    // Names at the start of each night, and the first time a type is met.
    const introducing =
      s.phase === PHASE.COUNTDOWN || (s.phase === PHASE.PLAYING && s.nightClock < INTRO_SECONDS);
    const hidden = s.paused || s.cutin || s.phase === PHASE.CLEARED;
    const [youX, youY] = toScreen(s.tracks[0]);
    const youShown = (s.tracks[0].flags & TRACK.VISIBLE) !== 0;
    const charging = s.charge >= 0;
    const held = []; // tags held under the top band this frame: their boxes
    const placed = []; // every tag drawn this frame: its box (yours first)

    s.tracks.forEach((track, who) => {
      const entry = this.#tags[who];
      if (!entry) return;
      const { tag, label, meter } = entry;
      const { flags, type } = track;
      const [x, y] = toScreen(track);
      let text = '';
      let alert = false;
      if (flags & TRACK.VISIBLE) {
        if (who === 0) {
          if (flags & TRACK.DANGER) text = 'EDGE!';
          else if (charging || (flags & TRACK.CHARGING) !== 0) text = 'YOU · CHARGING';
          else text = flags & TRACK.SAFE ? 'YOU · SAFE' : 'YOU';
        } else if (flags & TRACK.TEETER) {
          text = 'TEETERING · RAM IT!';
        } else if (flags & TRACK.SPINNING) {
          text = '! WHIRLWIND · RAM IT';
          alert = true;
        } else if (flags & TRACK.WINDUP) {
          text = '! RAM INCOMING';
          alert = true;
        } else if (flags & TRACK.HATCHING) {
          text = 'HATCHING';
        } else if (flags & TRACK.SHOVING) {
          text = 'SHOVING';
          alert = true;
        } else if (flags & TRACK.DIZZY) {
          text = flags & TRACK.BOSS ? 'WOBBLY · RAM IT' : 'DIZZY · RAM IT';
        } else if (flags & TRACK.SAFE) {
          text = 'SAFE';
        } else if ((flags & TRACK.HEAVY) !== 0 && youShown && Math.hypot(x - youX, y - youY) < HEAVY_NEAR * height) {
          text = type === TYPE_GOLDEN ? 'PERFECT RAMS ONLY' : 'HEAVY · CHARGE UP';
        } else if (introducing || s.meeting.has(type) || (flags & TRACK.BOSS) !== 0) {
          text = typeOf(type).name;
        }
      }
      // Off the sides or the bottom: no tag (clamped, it sat on the HUD's
      // corners). Over the top it is kept: that is a big one up close.
      const offScreen = x < 0 || x > width || y > height;
      tag.hidden = !text || hidden || offScreen;
      if (tag.hidden) return;
      if (entry.type !== type) {
        entry.type = type;
        tag.style.setProperty('--tag', typeOf(type).color);
      }
      setText(label, text);
      const open = who !== 0 && (flags & (TRACK.DIZZY | TRACK.TEETER)) !== 0 && !alert;
      const boss = (flags & TRACK.BOSS) !== 0;
      tag.classList.toggle('alert', alert);
      tag.classList.toggle('open', open);
      tag.classList.toggle('boss', boss);
      if (who === 0) {
        tag.classList.toggle('danger', (flags & TRACK.DANGER) !== 0);
        tag.classList.toggle('charging', charging);
      }
      // The game anchors a tag at the top of the dreidel's handle: it sits
      // just over it whatever the camera (a fixed height in the world put
      // YOU over the dreidel behind yours at a low camera, 2026-12-04). It
      // stays on screen and below the top band (a big boss near the top
      // put its tag over the letters). Its size is measured again whenever
      // anything that sets it changes: the words, the classes that change
      // the type (alert, open, boss), and --u (the window's size).
      const sizeKey = `${text}|${alert}|${open}|${boss}|${u}`;
      if (entry.sizeKey !== sizeKey) {
        entry.sizeKey = sizeKey;
        entry.w = tag.firstChild.offsetWidth;
        entry.h = tag.firstChild.offsetHeight;
      }
      const margin = TAG_MARGIN * u;
      const arrow = who === 0 ? YOU_ARROW * u : 0;
      const half = entry.w / 2 + margin;
      let tx = half * 2 < width ? Math.min(Math.max(x, half), width - half) : width / 2;
      const floor = this.#bandBottom + entry.h + margin;
      let ty = Math.min(Math.max(y - (TAG_GAP * u + arrow), floor), height - arrow - margin);
      if (ty <= floor + 0.5) {
        // Held under the band, tags fall into one row: one that would cover
        // another held there goes just below it instead (2026-12-04: at the
        // close camera PRISM's tag sat hidden under DODGER's).
        const left = tx - entry.w / 2;
        const right = tx + entry.w / 2;
        const gap = 2 * u;
        for (let moved = true; moved; ) {
          moved = false;
          for (const p of held) {
            if (left < p.right + gap && right > p.left - gap && ty - entry.h < p.bottom + gap && ty + arrow + gap > p.top) {
              ty = p.bottom + gap + entry.h;
              moved = true;
            }
          }
        }
        held.push({ left, right, top: ty - entry.h, bottom: ty + arrow });
      } else {
        // Anywhere else, a tag that would cover one already drawn (yours is
        // drawn first) steps aside: sideways, away from that one, if that is
        // the shorter way (it stays level with its own dreidel), else up over
        // it (2026-12-05: a Charger's RAM INCOMING sat half over YOU). The
        // way it went last frame is kept unless the other is clearly shorter
        // (TAG_DODGE_STICK), so it does not flick between the two as two
        // dreidels cross; with no room up, below, kept on screen.
        const gap = 2 * u;
        let dodged = null;
        for (let tries = 0; tries <= placed.length; tries++) {
          const left = tx - entry.w / 2;
          const right = tx + entry.w / 2;
          const p = placed.find((q) => left < q.right + gap && right > q.left - gap && ty - entry.h < q.bottom + gap && ty + arrow + gap > q.top);
          if (!p) break;
          const side = tx >= (p.left + p.right) / 2 ? p.right + gap - left : -(right - (p.left - gap));
          const up = ty - (p.top - gap - arrow);
          const roomUp = p.top - gap - arrow >= floor;
          const roomSide = tx + side - entry.w / 2 >= margin && tx + side + entry.w / 2 <= width - margin;
          const slack = TAG_DODGE_STICK * u;
          let goSide = Math.abs(side) <= up;
          if (entry.dodge === 'side') goSide = Math.abs(side) <= up + slack;
          else if (entry.dodge === 'up') goSide = Math.abs(side) + slack < up;
          if (roomSide && (goSide || !roomUp)) {
            tx += side;
            dodged = 'side';
          } else if (roomUp) {
            ty = p.top - gap - arrow;
            dodged = 'up';
          } else {
            ty = Math.min(p.bottom + gap + entry.h, height - arrow - margin);
            dodged = 'down';
          }
        }
        entry.dodge = dodged;
      }
      placed.push({ left: tx - entry.w / 2, right: tx + entry.w / 2, top: ty - entry.h, bottom: ty + arrow });
      tag.style.transform = `translate(${tx.toFixed(1)}px, ${ty.toFixed(1)}px)`;
      if (meter) {
        // While charging it shows the charge, in gold; otherwise the ram.
        meter.style.transform = `scaleX(${clamp01(charging ? s.charge : s.ram)})`;
        meter.style.background = charging ? 'var(--gold)' : s.ram >= 0.999 ? 'var(--green)' : 'var(--you)';
      }
    });

    this.#tagBoxes = placed;

    const { aim } = s;
    const aiming = aim.shown && charging && !hidden;
    this.#aim.style.display = aiming ? '' : 'none';
    if (aiming) {
      const ax1 = ((aim.x1 + 1) / 2) * width;
      const ay1 = ((1 - aim.y1) / 2) * height;
      const ax2 = ((aim.x2 + 1) / 2) * width;
      const ay2 = ((1 - aim.y2) / 2) * height;
      this.#aimLine.setAttribute('x1', ax1);
      this.#aimLine.setAttribute('y1', ay1);
      this.#aimLine.setAttribute('x2', ax2);
      this.#aimLine.setAttribute('y2', ay2);
      const angle = (Math.atan2(ay2 - ay1, ax2 - ax1) * 180) / Math.PI;
      this.#aimHead.setAttribute('transform', `translate(${ax2} ${ay2}) rotate(${angle})`);
      this.#aimRing.setAttribute('cx', ax2);
      this.#aimRing.setAttribute('cy', ay2);
      this.#aimRing.style.display = aim.assisted ? '' : 'none';
      this.#aim.classList.toggle('full', s.charge >= 0.999);
      this.#aim.classList.toggle('straining', s.charge >= 1.4);
    }
  }

  // A quiet "POT" where the hole is, so players learn where it is.
  #renderPot(s) {
    const { pot } = s;
    this.#pot.hidden = !pot.shown || s.paused || s.cutin;
    if (this.#pot.hidden) return;
    const x = ((pot.x + 1) / 2) * window.innerWidth;
    const y = ((1 - pot.y) / 2) * window.innerHeight;
    this.#pot.style.transform = `translate(${x.toFixed(1)}px, ${y.toFixed(1)}px)`;
  }

  // ── Events ───────────────────────────────────────────────────────────────

  // Text where it happened (x, y: the screen, -1..1, y up), kept on screen
  // and clear of what is already there.
  pop(x, y, text, { color, big = false, detail = '' } = {}) {
    const node = el('div', `dd-pop${big ? ' big' : ''}`, this.#root);
    node.textContent = text;
    if (detail) el('small', '', node).textContent = detail;
    if (color) node.style.setProperty('--pop', color);
    // Placed once the cues of this frame are all in (a microtask, before the
    // frame is drawn): every pop-up that came with them is measured in one
    // go, then each is placed clear of those placed before it.
    const { innerWidth: width, innerHeight: height } = window;
    const pop = { node, px: ((x + 1) / 2) * width, py: ((1 - y) / 2) * height, until: performance.now() + 1000 };
    this.#pops.push(pop);
    this.#unplaced.push(pop);
    if (this.#unplaced.length === 1) queueMicrotask(() => this.#placeNewPops());
    setTimeout(() => {
      node.remove();
      this.#pops = this.#pops.filter((p) => p !== pop);
    }, 1000);
  }

  #placeNewPops() {
    const batch = this.#unplaced;
    this.#unplaced = [];
    // All the reads, then all the writes: one layout for the lot. (The
    // animation's scale does not change these sizes.)
    for (const pop of batch) {
      pop.w = pop.node.offsetWidth * 1.12;
      pop.h = pop.node.offsetHeight;
    }
    for (const pop of batch) if (pop.node.isConnected) this.#placePop(pop, pop.px, pop.py);
  }

  // Puts a pop-up at (px, py), or the nearest spot to it where it covers
  // nothing for its whole rise: another pop-up, the banner, the candles, a
  // tag, the top band. From the tags' last frame and boxes kept as each
  // thing was made: no layout is read here.
  #placePop(pop, px, py) {
    const { innerWidth: width, innerHeight: height } = window;
    const now = performance.now();
    const gap = POP_GAP * this.#unit;
    const { w, h } = pop;
    const boxAt = (cx, cy) => ({ left: cx - w / 2, right: cx + w / 2, top: cy - POP_RISE * h, bottom: cy + h / 2 });
    const others = [...this.#tagBoxes, ...this.#pops.filter((p) => p !== pop && p.box && p.until > now).map((p) => p.box)];
    for (const box of [this.#bannerBox, this.#candlesBox]) if (box && box.until > now) others.push(box);
    const lowest = Math.max(POP_Y[0] * height, this.#bandBottom + gap + POP_RISE * h);
    const fit = (value, lo, hi) => (lo <= hi ? Math.min(Math.max(value, lo), hi) : (lo + hi) / 2);
    const cx0 = fit(px, Math.max(POP_X[0] * width, w / 2 + gap), Math.min(POP_X[1] * width, width - w / 2 - gap));
    const cy0 = fit(py, lowest, POP_Y[1] * height);
    const covered = (box) => {
      let area = 0;
      for (const o of others) {
        const ox = Math.min(box.right, o.right + gap) - Math.max(box.left, o.left - gap);
        const oy = Math.min(box.bottom, o.bottom + gap) - Math.max(box.top, o.top - gap);
        if (ox > 0 && oy > 0) area += ox * oy;
      }
      return area;
    };
    // Up first (it rises anyway), then down, then to the sides; the nearest
    // free spot wins, else the least covered.
    let best = null;
    const stepY = 0.75 * h + gap;
    const stepX = 0.55 * w + gap;
    for (let ring = 0; ring <= 4 && !(best && best.area === 0); ring++) {
      const offsets = ring === 0 ? [[0, 0]] : [[0, -ring], [0, ring], [-ring, 0], [ring, 0], [-ring, -ring], [ring, -ring], [-ring, ring], [ring, ring]];
      for (const [i, j] of offsets) {
        const cx = fit(cx0 + i * stepX, Math.max(POP_X[0] * width, w / 2 + gap), Math.min(POP_X[1] * width, width - w / 2 - gap));
        const cy = fit(cy0 + j * stepY, lowest, POP_Y[1] * height);
        const box = boxAt(cx, cy);
        const area = covered(box);
        if (!best || area < best.area) best = { cx, cy, box, area };
        if (area === 0) break;
      }
    }
    pop.box = best.box;
    pop.node.style.left = `${best.cx.toFixed(1)}px`;
    pop.node.style.top = `${best.cy.toFixed(1)}px`;
  }

  // A box for something fixed on screen for a while (banner, candles), measured once.
  #fixedBox(node, until) {
    const r = node.getBoundingClientRect();
    return { left: r.left, right: r.right, top: r.top, bottom: r.bottom, until };
  }

  // Pop-ups already up that a new banner (or the candles) would cover move
  // off it.
  #clearPopsFrom(box) {
    const now = performance.now();
    for (const pop of this.#pops) {
      const b = pop.box;
      if (pop.until > now && b && b.left < box.right && b.right > box.left && b.top < box.bottom && b.bottom > box.top) {
        this.#placePop(pop, (b.left + b.right) / 2, b.top + POP_RISE * pop.h);
      }
    }
  }

  banner(text, detail = '', color = '', seconds = 1.5) {
    this.#banner?.remove();
    const node = el('div', 'dd-banner', this.#root);
    node.textContent = text;
    if (detail) el('small', '', node).textContent = detail;
    if (color) node.style.setProperty('--banner', color);
    node.style.animationDuration = `${seconds}s`;
    this.#banner = node;
    const until = performance.now() + seconds * 1000;
    this.#bannerBox = this.#fixedBox(node, until);
    this.#clearPopsFrom(this.#bannerBox);
    setTimeout(() => {
      node.remove();
      if (this.#banner === node) this.#bannerBox = null;
    }, seconds * 1000 + 50);
  }

  // Shown through the countdown that follows (see render).
  nightIntro(night, features) {
    setText(this.#introNight, `NIGHT ${night}`);
    let html = NIGHT_COPY[night];
    if (html === undefined) {
      const board = FEATURE_NAMES.filter(([bit]) => features & bit).map(([, name]) => name);
      html = ['Endless. Keep spinning', ...board].join(' · ');
    }
    const boss = TYPES[TYPE_BOSS + ((night - 1) % 8)];
    html += `<br><small>Tonight's boss: <b style="color:${boss.color}">${boss.name}${night % 8 === 7 ? 'S' : ''}</b></small>`;
    this.#introSub.innerHTML = html;
  }

  // The chanukiah's row: `lit` of eight, the newest one flaring.
  candles(lit) {
    this.#candles?.remove();
    const count = Math.max(1, Math.min(NIGHTS, lit));
    const node = el('div', 'dd-candles', this.#root);
    const row = el('div', '', node);
    for (let i = 0; i < NIGHTS; i++) {
      // Lit right to left, as the chanukiah is.
      const on = i >= NIGHTS - count;
      el('i', `${on ? 'on' : ''}${i === NIGHTS - count ? ' new' : ''}`, row);
    }
    el('small', '', node).textContent = `${count} ${count === 1 ? 'candle' : 'candles'} lit`;
    this.#candles = node;
    this.#candlesBox = this.#fixedBox(node, performance.now() + 3500);
    this.#clearPopsFrom(this.#candlesBox);
    setTimeout(() => {
      node.remove();
      if (this.#candles === node) this.#candlesBox = null;
    }, 3550);
  }

  clearMessages() {
    this.#banner?.remove();
    this.#candles?.remove();
    this.#bannerBox = null;
    this.#candlesBox = null;
    for (const node of this.#root.querySelectorAll('.dd-pop')) node.remove();
    this.#pops = [];
  }

  newRun() {
    this.#skipped.clear();
    this.#lesson = null;
    this.clearMessages();
  }

  comboUp() {
    restartAnimation(this.#combo, 'up');
  }

  ramDenied() {
    restartAnimation(this.#ram, 'denied');
  }

  lifeLost() {
    restartAnimation(this.#lives, 'hurt');
  }


  setMuted(muted) {
    for (const button of this.#soundButtons) button.textContent = muted ? 'Sound: off' : 'Sound: on';
  }

  setFullscreen(active) {
    this.#fullscreen = active;
  }

  #renderPauseTip() {
    const key = (text) => `<span class="dd-key">${text}</span>`;
    this.#pauseTip.innerHTML = both(
      `${key('W A S D')} move · ${key('HOLD SPACE')} or the mouse: charge, release to ram · ${key('C')} camera<br>` +
        `${key(RESUME_KEY)} resume · ${key('M')} sound · ${key('F')} fullscreen`,
      `${key('LEFT THUMB')} move · ${key('HOLD RAM')} charge, let go to ram`,
    );
  }

  // `victory`: all eight nights, this time. `won`: at some point this run
  // (an endless run that ended after a victory).
  showResults(r) {
    const f = this.#final;
    f.heading.textContent = r.victory ? 'CHAG SAMEACH!' : 'OUT OF DREIDELS';
    let reached = `Reached night ${r.night}`;
    if (r.victory) reached = 'All eight nights';
    else if (r.won) reached = `All eight lit, then night ${r.night}`;
    f.reached.textContent = reached;
    f.score.textContent = r.score;
    let record = `Best ${r.best} · night ${r.bestNight}`;
    if (r.record && r.nightRecord) record = 'NEW BEST! SCORE AND NIGHT';
    else if (r.record) record = 'NEW BEST SCORE!';
    else if (r.nightRecord) record = 'NEW BEST NIGHT!';
    f.record.textContent = record;
    f.night.textContent = r.night;
    f.knockouts.textContent = r.knockouts;
    f.combo.textContent = r.bestCombo > 1 ? `×${r.bestCombo}` : '—';
    f.miracles.textContent = r.miracles;
    f.bosses.textContent = r.bosses;
    f.primary.innerHTML = `${r.victory ? 'KEEP SPINNING' : 'PLAY AGAIN'} ${both('<span class="dd-key">SPACE</span>', '')}`;
    f.restart.hidden = !r.victory;
    f.tip.textContent = tipFor(r, this.#touch);
    this.clearMessages();
  }
}

// The one thing most worth trying next time.
function tipFor(r, touch) {
  if (r.victory) return 'The nights go on, and so does the score. How far can you spin?';
  if (r.knockouts === 0) {
    return `Tip: get between a rival and the middle, hold ${touch ? 'RAM' : 'SPACE'}, aim at it, then let go to ram it outward.`;
  }
  if (r.selfFalls >= 2 && r.selfFalls >= r.knockedOff) {
    return 'Tip: the edge is a cliff for you too. Charge in the middle, not at the lip.';
  }
  if (r.knockedOff >= 2) {
    return 'Tip: when a rival rears back (RAM INCOMING), sidestep. With the edge behind you, the Charger flies off instead: BAITED.';
  }
  if (r.perfects === 0) return 'Tip: let go the moment the charge turns gold. A PERFECT ram scores +50.';
  if (r.bosses === 0) return 'Tip: a boss only budges. Ram it again straight away: each ram in a row shoves it further.';
  if (r.night >= 3 && r.potKnockouts === 0) return 'Tip: ram them into the Pot for +100.';
  if (r.bestCombo < 3) return 'Tip: knock them off back to back. The combo climbs to ×5.';
  if (r.miracles === 0) return 'Tip: chase the glowing letters. Miracle Spin doubles knockouts.';
  return 'Tip: a full charge launches far and beats a rival’s ram head-on.';
}
