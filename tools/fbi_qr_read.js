// Reads QR codes from pictures with macOS itself, to check tools/fbi_qr.py:
//   osascript -l JavaScript tools/fbi_qr_read.js qr.png
// Prints what each one says, or NOT READ.
ObjC.import('CoreImage'); ObjC.import('Foundation');
function run(argv) {
  var out = [];
  for (var k = 0; k < argv.length; k++) {
    var img = $.CIImage.imageWithContentsOfURL($.NSURL.fileURLWithPath(argv[k]));
    var det = $.CIDetector.detectorOfTypeContextOptions('CIDetectorTypeQRCode', $(), $({CIDetectorAccuracy: 'CIDetectorAccuracyHigh'}));
    var f = det.featuresInImage(img);
    out.push(f.count > 0 ? ObjC.unwrap(f.objectAtIndex(0).messageString) : 'NOT READ');
  }
  return out.join('\n');
}
