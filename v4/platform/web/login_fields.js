/*
 * The fields over the login form. The game draws the form on its canvas, and a browser's password manager offers,
 * fills in and saves only what is in a real one. So a real form lies over the drawn one, transparent (index.html):
 *
 *     the game to the page    update(form), when something of the drawn form has changed: where its two lines are,
 *                             which has the focus, the name, how long the password is
 *     the page to the game    what a field holds, that it has the focus, and Enter: commands on the bus
 *                             (login_fields_web.c)
 *
 * While the form is there the keys are these fields': SDL does not hear them, or the game would type them twice.
 * Escape and what is let go of it hears.
 *
 * The password is in its field and nowhere else in the page. It stays there until the server has answered, for a
 * password manager offers to save it when the login has gone through: by then the game has forgotten it.
 */
'use strict';

class LoginFields {
  static #NAME = 0;
  static #PASSWORD = 1;
  static #MOST_CHARACTERS = 320; /* v3's rs_title.h, RS_TITLE_FIELD_LEN; less one */
  #form;
  #inputs;
  #drawn = { showing: false, connecting: false, inGame: false }; /* as the game told it last */
  #isSaving = false;

  constructor(form) {
    this.#form = form;
    this.#inputs = [...form.querySelectorAll('input')];
    this.#inputs.forEach((input, field) => this.#watchInput(input, field));
    form.addEventListener('submit', (event) => {
      event.preventDefault(); /* the game logs in */
      if (!this.#isSaving) Module._WebClient_SubmitLoginForm();
    });
    addEventListener('resize', () => this.#place());
    /* A browser that fills in a login as the page comes may keep it to itself until the player does something; and
     * then it says so to nobody, in some. */
    for (const kind of ['pointerdown', 'keydown']) document.addEventListener(kind, () => this.#sendFilled(), true);
    /* A click beside the fields leaves the focus where the game draws it. */
    document.addEventListener('click', (event) => this.#keepFocus(event));
    this.#shareKeyboard();
  }

  get isShown() {
    return !this.#form.hidden;
  }

  #watchInput(input, field) {
    input.maxLength = LoginFields.#MOST_CHARACTERS;
    for (const kind of ['input', 'change']) input.addEventListener(kind, () => this.#send(field));
    input.addEventListener('focus', () => {
      this.#moveCaretToEnd(input);
      Module._WebClient_FocusLoginField(field);
    });
    input.addEventListener('pointerup', () => this.#moveCaretToEnd(input));
    input.addEventListener('keydown', (event) => {
      if (event.key !== 'Escape') event.stopPropagation();
      this.#handleKey(event, field);
    });
    input.addEventListener('keypress', (event) => event.stopPropagation());
  }

  /* As the drawn form does it. */
  #handleKey(event, field) {
    if (event.key === 'Enter' && field === LoginFields.#NAME) this.#inputs[LoginFields.#PASSWORD].focus();
    else if (event.key === 'Tab') this.#inputs[1 - field].focus();
    else if (event.key !== 'ArrowLeft' && event.key !== 'Home') return;
    event.preventDefault();
  }

  /* There alone the game draws one. */
  #moveCaretToEnd(input) {
    if (input.selectionStart === input.selectionEnd) input.setSelectionRange(input.value.length, input.value.length);
  }

  #send(field) {
    Module.ccall('WebClient_SetLoginField', null, ['number', 'string'], [field, this.#inputs[field].value]);
  }

  #sendFilled() {
    if (!this.isShown || this.#drawn.connecting) return;
    const [name, password] = this.#inputs;

    if (name.value && name.value !== this.#drawn.username) this.#send(LoginFields.#NAME);
    if (password.matches(':-webkit-autofill') && password.value.length !== this.#drawn.passwordLen)
      this.#send(LoginFields.#PASSWORD);
  }

  #keepFocus(event) {
    if (this.isShown && event.target.id === 'canvas') this.#focusDrawnField();
  }

  #focusDrawnField() {
    this.#inputs[this.#drawn.focus].focus({ preventScroll: true });
  }

  /* On a phone the game asks for the keyboard when something is to be typed, and the page's hidden field brings it up
   * (torirs_pagecore.js). While these fields are there it is theirs; and a tap beside them, which gives the hidden one
   * the focus, gives it back within the tap: only then iOS lets the keyboard stay. */
  #shareKeyboard() {
    const show = globalThis.torirsSoftKeyboard;

    globalThis.torirsSoftKeyboard = (isWanted) => {
      if (isWanted && this.isShown) this.#focusDrawnField();
      else show(isWanted);
    };
    if (torirsMobileDevice.mobile)
      document.addEventListener('touchend', (event) => this.#keepFocus(event), { capture: true, passive: true });
  }

  /* From the canvas's pixels to the page's. */
  #place() {
    const canvas = document.getElementById('canvas');
    const area = canvas.getBoundingClientRect();

    if (!this.#drawn.showing) return;
    this.#drawn.fields.forEach((line, field) => Object.assign(this.#inputs[field].style, {
      left: `${area.left + line.x * area.width / this.#drawn.backingW}px`,
      top: `${area.top + line.y * area.height / this.#drawn.backingH}px`,
      width: `${line.w * area.width / this.#drawn.backingW}px`,
      height: `${line.h * area.height / this.#drawn.backingH}px`,
    }));
  }

  /* What the game has now: a name that was there before the page came, a field that it has emptied, or one that takes
   * fewer letters. */
  #followGame() {
    const [name, password] = this.#inputs;

    if (name.value !== this.#drawn.username) name.value = this.#drawn.username;
    if (password.value.length > this.#drawn.passwordLen) password.value = password.value.slice(0, this.#drawn.passwordLen);
  }

  /* `form`: v3's (platform_sdl2.c, sdl_web_credential_form). It shows while a login is on its way, too. */
  update(form) {
    const before = this.#drawn;

    this.#drawn = form;
    if (form.inGame && before.showing && before.connecting) this.#offerToSave();
    if (before.inGame && !form.inGame && window.PasswordCredential) navigator.credentials.preventSilentAccess();
    if (form.showing && !form.connecting) this.#followGame();
    for (const input of this.#inputs) input.readOnly = form.connecting;
    if (!form.showing) {
      if (!form.passwordLen) this.#clear();
      this.#hide();
      return;
    }
    const isNew = this.#form.hidden;
    this.#form.hidden = false;
    this.#place();
    if (isNew || this.#form.contains(document.activeElement)) this.#focusDrawnField();
    if (isNew && !form.username) this.#askBrowser();
  }

  #hide() {
    if (this.#form.contains(document.activeElement)) document.activeElement.blur();
    this.#form.hidden = true;
  }

  #clear() {
    for (const input of this.#inputs) input.value = '';
  }

  /* Its list of saved logins, where it has one that a page may ask for (Chrome). What the player chooses is as good as
   * filled in. */
  async #askBrowser() {
    if (!window.PasswordCredential) return;
    const saved = await navigator.credentials.get({ password: true, mediation: 'optional' }).catch(() => null);

    if (!saved || !this.isShown || this.#drawn.connecting) return;
    [saved.id, saved.password].forEach((value, field) => {
      this.#inputs[field].value = value;
      this.#send(field);
    });
    this.#inputs[LoginFields.#PASSWORD].focus(); /* where Enter logs in */
  }

  /* A form that is sent, and then is gone: so most of them know that a login went through. Chrome is told. */
  #offerToSave() {
    if (!this.#inputs.every((input) => input.value)) return;
    this.#isSaving = true;
    this.#form.requestSubmit();
    this.#isSaving = false;
    if (window.PasswordCredential)
      navigator.credentials.store(new PasswordCredential(this.#form)).catch(() => {});
  }
}

const loginFields = new LoginFields(document.getElementById('login-fields'));
