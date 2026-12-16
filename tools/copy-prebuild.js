// Copies the addon cmake-js just built to prebuilds/<platform>-<arch>/psd_native.node, where
// node-gyp-build finds it in the published package (npm run package:prebuild).
import { copyFileSync, mkdirSync } from 'node:fs';
import { join } from 'node:path';

const dir = join('prebuilds', `${process.platform}-${process.arch}`);
mkdirSync(dir, { recursive: true });
copyFileSync(join('build', 'Release', 'psd_native.node'), join(dir, 'psd_native.node'));
console.log(join(dir, 'psd_native.node'));
