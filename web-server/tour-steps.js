// tour-steps.js — the guided tour of the Panorama's own pages (web/tour.js
// draws it; on a station's page its own tour runs in the frame, server-app.js)
//
// Part of IonoSpotter. GPL-3.0-or-later. Copyright (C) 2026 Dan Pech OK1HRA.
'use strict';

window.SK_TOUR = {
  home: [
    { sel: 'nav', t: 'The pages',
      x: '<b>Home</b> shows the spots of every QTH together, <b>Compare</b> sets stations side by side. Once one QTH is picked, its own Status, Statistics and Waterfall stand here too (and Time signals, if it receives them). <b>Tour</b> starts this guide again, <b>About</b> says who made it (on a phone both are under <b>More</b>).' },
    { sel: ['#feed-address', '#srv-strip'], t: 'At a glance',
      x: 'The telnet address for a logger or a cluster client: every spot of every QTH in one stream. Then the stations online, the calls spotted in the last half hour, the telnet clients, OPs — the windows of this page open now — and the version. A click on the telnet clients or the OPs lists who is connected.' },
    { sel: '#map-age', t: 'How far back',
      x: 'The age of the spots shown: 5, 10, 15 or 30 minutes. It holds for the whole page.' },
    { sel: '.sv-side', t: 'The QTHs',
      x: 'Every station that sends its spots here, with how many it heard. The tick counts it or leaves it out, on the map and in every table. A click on its call shows that station alone, with the paths of its spots; again: everyone.' },
    { sel: ['#worldmap', '#azmap'], t: 'The map',
      x: 'A green diamond is a spotter\'s QTH, a dot a station spotted, in its band\'s colour. Drag moves the map, Ctrl and the wheel zoom, a spot under the mouse says who heard it. The buttons over the map switch its layers.' },
    { sel: '.wm-tabs', t: 'World or azimuthal',
      x: 'The world map shows every QTH at once. The azimuthal one is drawn around your own place: type your locator and every distance and bearing on it is true from there. This browser remembers both.' },
    { sel: '#ladder', t: 'The bands',
      x: 'A row a band: its spots by mode, the continents they come from, and the QTHs that decode it now. An eye is a filter for the whole page: <b>OFF</b> leaves a band, a mode or a continent out, <b>ONLY</b> keeps it alone, <b>ALL</b> brings the group back.' },
    { sel: '#qth', t: 'The stations',
      x: 'What each one heard and decodes now — a click there lists its bands, their ranges and its decoders — and its own pages, when its operator shares them. A station that went offline stays below with the time it was last here.' },
    { sel: '#dxc .dxc-bar', t: 'The DX cluster',
      x: 'The newest spots as a DX cluster shows them. <b>columns</b> picks the columns shown.' },
    { sel: '#dxc table', t: 'Who heard it, and listening',
      x: '<b>Heard by</b> says how many QTHs heard the call; a click lists them with their SNR. The speaker offers the waterfalls of those that share theirs, tuned to the spot.' },
  ],
  compare: [
    { sel: '#cmp-st', t: 'The stations',
      x: 'Pick two or more. A station counts only for the time it was decoding the band and mode, so nobody loses for a band it does not listen to.' },
    { sel: '.cmp-row', t: 'What to compare',
      x: 'The last 24 hours, 7 or 30 days; one band or mode, or all of them.' },
    { sel: '#cmp-out', t: 'The result',
      x: 'How much of what could be heard each one heard, what it heard alone, and how much louder one hears a station than the other — by band, by hour and by direction.' },
  ],
};
