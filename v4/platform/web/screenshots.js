/*
 * What a plugin asks about the pictures that it has kept (v3's plugin/task_plugin_io.h,
 * CreateTask_PluginFiles). A desktop answers from a folder; here they lie in the browser's store, and
 * leave it as a download.
 *
 *     list       dir=    every picture below it: path, time and size. The last two are 0: to say them
 *                        the store would have to read each picture
 *     download   path=   one of them; without a path all of `dir`, as one .zip
 *
 * There is no folder to show or to choose. The first line of an answer says how it went. How a .zip is
 * made and how a page saves a file is v3's: screenshot_rules.js, taken out of its page at the build.
 */
'use strict';

const crc32 = crcOf; /* v3's name for it */

async function downloadScreenshots(store, folder, names) {
  const entries = [];

  for (const name of names) {
    const bytes = await store.fileGet(`own/${folder}${name}`);
    if (bytes) entries.push({ name, bytes });
  }
  if (!entries.length) return 'error: there are no pictures to download yet\n';
  const when = new Date().toISOString().slice(0, 19).replace(/[T:]/g, '-');
  saveDownload(`screenshots_${when}.zip`, zipStored(entries), 'application/zip');
  return `ok\n${entries.length}\n`;
}

async function answerScreenshotsRequest(store, verb, body) {
  const asked = Object.fromEntries(body.split('\n').filter((line) => line.includes('='))
    .map((line) => line.replace(/\r$/, '').split(/=(.*)/s)));
  const folder = asked.dir ? `${asked.dir.replace(/\/+$/, '')}/` : '';
  const listPictures = async () => (folder ? await store.fileKeysUnder(`own/${folder}`) : [])
    .filter((key) => /\.png$/i.test(key)).map((key) => key.slice(`own/${folder}`.length));

  if (verb === 'list') return `ok\n${(await listPictures()).map((name) => `${name}\t0\t0\n`).join('')}`;
  if (verb === 'reveal' || verb === 'pick_folder')
    return 'unsupported: a browser keeps them in its own storage; download them\n';
  if (verb !== 'download') return `error: no files/${verb}\n`;
  if (!asked.path) return downloadScreenshots(store, folder, await listPictures());
  const bytes = await store.fileGet(`own/${asked.path}`);
  if (!bytes) return `error: ${asked.path} is not stored in this browser\n`;
  saveDownload(asked.path.slice(asked.path.lastIndexOf('/') + 1), bytes, 'image/png');
  return 'ok\n1\n';
}
