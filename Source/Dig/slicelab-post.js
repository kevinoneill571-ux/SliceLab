// SliceLab: loaded on the Dig page after Crate-Digger's sources and helpers, just before
// its app.js. It narrows Crate-Digger to what SliceLab 1.0 ships:
//
//  - Three sources: Citizen DJ (Library of Congress), NASA and Wikimedia Commons.
//  - Only results you can use in a released track: Non-commercial, Unclear and
//    ShareAlike (CC BY-SA, GFDL, GPL, Free Art License) results are never shown.
//  - The credit line each archive asks for, sent to SliceLab with the sample.
//  - No stem separation, Community packs, folder export or Live features.
(function () {
  'use strict';

  const KEEP = ['cdj', 'nasa', 'wm'];
  const PER_SOURCE = 20;
  const WIKIMEDIA_FETCH = 100; // ask for more, so ~20 survive the filter below

  // ---------- Which results are shown ----------
  const COPYLEFT = /by-sa|\bsa\b|share.?alike|gfdl|\bgpl\b|free art|\bfal\b|copyleft/i;
  function usable(r) {
    const l = r.license || {};
    if (l.tier !== 'clear' && l.tier !== 'credit') return false;
    return !COPYLEFT.test((l.text || '') + ' ' + (l.label || '') + ' ' + (l.url || ''));
  }

  // ---------- Credit lines ----------
  // Citizen DJ: each collection's "Suggested credit line", word for word from its
  // citizen-dj.labs.loc.gov/<collection>/use/ page. Joe Smith's is required; the rest are
  // recommended.
  const CDJ_CREDIT = {
    'loc-edison': 'Citizen DJ Project, Library of Congress, Motion Picture, Broadcasting, and Recorded Sound Division.',
    'loc-variety-stage': 'Citizen DJ Project, Library of Congress, Motion Picture, Broadcasting, and Recorded Sound Division.',
    'loc-joe-smith': 'Citizen DJ Project, Joe Smith Collection at the Library of Congress, Motion Picture, Broadcasting and Recorded Sound Division.',
    'loc-fma': 'Citizen DJ Project, Free Music Archive archived website at the Library of Congress, Web Archives Division.',
    'loc-musicbox': 'Citizen DJ Project, Dyann Arthur and Rick Arthur collection of MusicBox Project materials (AFC 2010/029) Archive of Folk Culture, American Folklife Center, Library of Congress.',
    'loc-tony-schwartz': 'Citizen DJ Project, Tony Schwartz Collection at the Library of Congress, Motion Picture, Broadcasting and Recorded Sound Division.',
    'loc-american-english-dialect-recordings': 'Citizen DJ Project, Center for Applied Linguistics collection (AFC 1986/022), American Folklife Center, Library of Congress.',
    'loc-national-screening-room': 'Citizen DJ Project, Library of Congress, Motion Picture, Broadcasting, and Recorded Sound Division.',
    'loc-jukebox-blues': 'Citizen DJ Project, Library of Congress, National Jukebox.',
    'loc-jukebox-jazz': 'Citizen DJ Project, Library of Congress, National Jukebox.',
    'loc-jukebox-folk-songs': 'Citizen DJ Project, Library of Congress, National Jukebox.',
    'loc-jukebox-opera': 'Citizen DJ Project, Library of Congress, National Jukebox.',
    'loc-jukebox-musical-theater': 'Citizen DJ Project, Library of Congress, National Jukebox.',
    'loc-jukebox-classical': 'Citizen DJ Project, Library of Congress, National Jukebox.',
    'loc-jukebox-popular': 'Citizen DJ Project, Library of Congress, National Jukebox.'
  };
  // Collections whose recordings are free to use because the Library cleared them for
  // Citizen DJ, not because they're public domain. Some are recordings of real people.
  const CDJ_CLEARED = /musicbox|tony-schwartz|dialect/;
  const CDJ_PEOPLE = /tony-schwartz|dialect|joe-smith/;
  const cdjCollection = (r) => {
    const m = /citizen-dj\.labs\.loc\.gov\/([^/]+)\/use\//.exec((r.license && r.license.url) || '');
    return m ? m[1] : '';
  };

  function fixCitizenDJ(r) {
    const uid = cdjCollection(r);
    r.license.credit = CDJ_CREDIT[uid] || 'Citizen DJ Project, Library of Congress.';
    if (uid === 'loc-joe-smith') {
      r.license.note = 'Free to use, even commercially, if you credit the copyright owner, Joe Smith. Use this credit: ' + r.license.credit;
    } else if (CDJ_CLEARED.test(uid)) {
      r.license.label = 'FREE TO USE';
      r.license.note = 'Free to use, even commercially: the Library of Congress cleared the rights for Citizen DJ. Crediting it is suggested.';
    }
    if (CDJ_PEOPLE.test(uid))
      r.license.note += ' These are real people’s voices: don’t use them in a way that suggests they endorse your track, or that could embarrass them.';
    return r;
  }

  // NASA: "Courtesy NASA", and no suggestion that NASA endorses the track. Recordings of
  // named astronauts and staff are people's voices, so they get a warning.
  const NASA_VOICE = /\b(astronaut|administrator|interview|remarks|speech|address|commander|pilot|crew|said|says|speaks|talks|voice|press conference|briefing|message)\b|["“”]/i;
  function fixNASA(r) {
    r.license.credit = 'Courtesy NASA.';
    if (r.license.tier === 'clear') {
      r.license.note = 'Public domain in the US. Credit it as “Courtesy NASA”. Don’t use NASA’s logo or suggest NASA endorses your track.';
      if (NASA_VOICE.test(r.title + ' ' + (r.creator || '')))
        r.license.note += ' This may be a real person’s voice: don’t use it to suggest they endorse your track.';
    }
    return r;
  }

  // Wikimedia Commons: credit the author (the file's Artist field, not the uploader), the
  // license and the file page.
  function fixWikimedia(r) {
    const by = (r.creator || '').trim();
    const lic = (r.license && r.license.text) || '';
    r.license.credit = '“' + r.title + '”' + (by ? ' by ' + by : '') + (lic ? ', ' + lic : '') + ', via Wikimedia Commons (' + r.pageUrl + ')';
    if (!by && r.license.tier === 'credit')
      r.license.note += ' The author isn’t listed here: check the file page before you release anything.';
    return r;
  }

  const FIX = { cdj: fixCitizenDJ, nasa: fixNASA, wm: fixWikimedia };

  // ---------- The sources ----------
  for (let i = SOURCES.length - 1; i >= 0; i--)
    if (!KEEP.includes(SOURCES[i].id)) SOURCES.splice(i, 1);
  for (const s of SOURCES) {
    const search = s.search.bind(s);
    s.search = async (q, limit = PER_SOURCE, keys) => {
      const ask = s.id === 'wm' ? Math.max(limit, WIKIMEDIA_FETCH) : limit;
      const found = await search(q, ask, keys);
      return found.filter(usable).slice(0, limit).map(FIX[s.id]);
    };
  }

  // The credit sent to SliceLab (and shown in its Source Credit) leads with the line the
  // archive asks for. It rides on the license object, which Crate-Digger copies onto
  // every section you cut from a result.
  const baseCredits = creditsText;
  window.creditsText = function (items, query) {
    const lines = items.filter((it) => it && it.license && it.license.credit).map((it) => 'Credit: ' + it.license.credit);
    return (lines.length ? lines.join('\n') + '\n\n' : '') + baseCredits(items, query);
  };

  // ---------- What's hidden ----------
  try { localStorage.removeItem('communityUrl'); } catch (e) {}
  const style = document.createElement('style');
  style.textContent = [
    // stem separation
    '[data-act="stems"]', '[data-act="separate"]', '[data-act^="stem-"]',
    // Community packs
    '[data-act^="cm-"]',
    // export to a folder (that stays in the Crate-Digger app and plugin)
    '[data-act="open-export"]', '[data-act="export-one"]', '[data-act="do-export"]',
    // Ableton Live
    '[data-act^="live-"]',
    // Settings only holds API keys for sources that aren't in Dig
    '[data-act="settings"]'
  ].join(',\n') + ' { display: none !important; }';
  document.head.appendChild(style);
})();
