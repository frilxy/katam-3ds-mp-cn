// Writes save images for tests of the menus: node save_images.js <folder>. Prints what katam_save.c says of each.
'use strict';
const fs = require('fs'), path = require('path'), S = require('./save_format.js');
const some = S.visited(100), spoil = (im, ...at) => { for (const a of at) im[a] ^= 0x55; return im; };
const images = {
    'blank.sav': Buffer.alloc(S.SIZE, 0xff),
    'empty.sav': S.image([]),
    'tutorial.sav': S.image([S.story(100)]),
    'zero.sav': S.image([S.story(300)]),
    'some.sav': S.image([some]),
    'complete.sav': S.image([S.complete()]),
    'file2and3.sav': S.image([null, some, S.complete()], 1),
    'all.sav': S.image([S.visited(30), some, S.complete()], 2),
    'onecopybad.sav': spoil(S.image([some, S.visited(30)]), S.fileAt(0) + 300),
    'filebad.sav': spoil(S.image([some, S.visited(30)]), S.fileAt(0) + 300, S.fileAt(0) + S.PART + 300),
    'headbad.sav': spoil(S.image([some]), 9, 21),
    'notasave.sav': Buffer.from(Array.from({ length: S.SIZE }, (_, i) => (i * 37 + 11) & 255)),
};
(async () => {
    const P = await S.program(), dir = process.argv[2];
    if (!dir) throw Error('a folder, please');
    for (const [name, im] of Object.entries(images)) {
        fs.writeFileSync(path.join(dir, name), im);
        const s = P.files(im);
        console.log(name.padEnd(16), s.kind.padEnd(6), 'last', s.last, ' ', s.files.map((f) => !f.valid ? f.used ? 'damaged' : '-' : f.used ? f.percent + ' %' : 'empty').join(', '));
    }
})();
