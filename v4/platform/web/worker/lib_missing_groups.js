/* Of the background thread's module, beside v3's platform_web_worker_io.js, which reads this
 * browser's store. What is not there would send the job back to the game's thread, as if the thread
 * had no network: on a first visit that was every map. Here the page is asked for it, which brings
 * it as it does for the game (reads.js), and the read waits. Only what the server has not either is
 * nowhere. */
addToLibrary({
  $MISSING_GROUPS__deps: ['$TORIRS_WORKER_IO'],
  $MISSING_GROUPS__postset: 'MISSING_GROUPS.open();',
  $MISSING_GROUPS: {
    open() {
      const name = new URLSearchParams(self.location.search).get('groups');
      if (!name) return; /* the page answers nobody */
      const page = new BroadcastChannel(name);
      const waiting = new Map();
      const readStore = TORIRS_WORKER_IO.workerGetMany;
      let last = 0;

      const ask = ({ table, archive }) => new Promise((resolve) => {
        waiting.set(++last, resolve);
        page.postMessage({ number: last, table, group: archive });
      });
      page.onmessage = ({ data }) => {
        const resolve = waiting.get(data.number);
        waiting.delete(data.number);
        if (resolve) resolve(data.bytes);
      };
      TORIRS_WORKER_IO.workerGetMany = async function (io, reads) {
        const rows = await readStore.call(this, io, reads);
        return Promise.all(rows.map((row, i) => row || ask(reads[i])));
      };
    },
  },
  worker_asks_the_page__deps: ['$MISSING_GROUPS'],
  worker_asks_the_page: () => {},
});
