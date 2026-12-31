/*
 * When the client runs. A picture is made in the browser's own callback for one; after it the
 * client's Tasks go on in messages, one round each, until the next is due. A message comes after
 * the picture is on its way and before the browser's next timer; between two of them the network,
 * the store and the player's hands are heard. Nobody waits: with nothing to do there is no message.
 *
 * A page that nobody sees is not called for pictures, and its timers are held back to one a second,
 * later to one a minute. The game has to go on, or its server lets go of it. So a small thread
 * says when it is time, and nothing is drawn.
 */
'use strict';

const HIDDEN_FRAME_MS = 100; /* five steps of the game: the most that it makes up for in one */

class Frames {
  #client;
  #channel = new MessageChannel();
  #posted = false;
  #timer = 0;
  #clock = null; /* the thread, while the page is hidden */
  #ended = false;
  onEnd = () => {};
  counts = { frames: 0, refreshes: 0, messages: 0 };

  constructor(client) {
    this.#client = client;
    this.#channel.port1.onmessage = () => {
      this.#posted = false;
      if (this.#ended) return;
      this.counts.messages++;
      this.#afterTurn(this.#client._WebClient_RunTasks());
    };
  }

  start() {
    document.addEventListener('visibilitychange', () => this.#followPage());
    this.#followPage();
    requestAnimationFrame(this.#refresh);
  }

  /* The client is no more: nobody calls it again. */
  stop() {
    this.#ended = true;
    this.#followPage();
  }

  #followPage() {
    const wanted = document.hidden && !this.#ended;

    if (wanted && !this.#clock) {
      const code = `setInterval(() => postMessage(0), ${HIDDEN_FRAME_MS})`;
      this.#clock = new Worker(URL.createObjectURL(new Blob([code], { type: 'text/javascript' })));
      this.#clock.onmessage = () => this.#frame(false);
    } else if (!wanted && this.#clock) {
      this.#clock.terminate();
      this.#clock = null;
    }
  }

  /* An answer is here, or there is something to do again. */
  wake() {
    if (this.#posted || this.#ended) return;
    this.#posted = true;
    this.#channel.port2.postMessage(0);
  }

  /* main_web.c: 0: now; above 0: in so many milliseconds; -1: when an answer has come. */
  #afterTurn(wanted) {
    if (wanted === 0) this.wake();
    else if (wanted > 0 && !this.#timer)
      this.#timer = setTimeout(() => {
        this.#timer = 0;
        this.wake();
      }, wanted);
  }

  #refresh = () => {
    if (this.#ended) return;
    requestAnimationFrame(this.#refresh);
    this.counts.refreshes++;
    if (!this.#clock) this.#frame(true);
  };

  #frame(isSeen) {
    const wanted = this.#client._WebClient_RunFrame(isSeen);

    if (wanted === -3) {
      this.stop();
      this.onEnd();
    }
    if (wanted < -1) return; /* -2: none is due */
    this.counts.frames++;
    this.#afterTurn(wanted);
  }
}
