// In front of ../tour.js, tour2rec.js or scenes.js: they play the game as the console does, with objects that live by the wide picture.
//   node -r ./wide_core.js ../tour.js OUT.bin 12000 5 bosses        needs build/ppu/wide (WIDE_BUILD), of the same sources as the library
'use strict';
const { Wide } = require('../../../ppu/test/wide.js');
require('../../../core/tests/core.js').Core.open = () => Wide.open(1);
