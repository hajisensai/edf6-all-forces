'use strict';

// Query links can open a specific language. Remember it for subsequent document pages.
const DocLang = (() => {
  const url = new URL(location.href);
  const requested = url.searchParams.get('lang');
  const explicit = requested === 'en' || requested === 'zh';
  let lang = explicit ? requested : 'zh';
  try {
    if (explicit) localStorage.setItem('edf6.docs.lang', requested);
    else if (localStorage.getItem('edf6.docs.lang') === 'en') lang = 'en';
  } catch { /* A language-specific URL still works with storage disabled. */ }

  const en = lang === 'en';
  document.documentElement.lang = en ? 'en' : 'zh-CN';
  if (en) {
    for (const el of document.querySelectorAll('[data-en]')) el.textContent = el.dataset.en;
    for (const attr of ['title', 'aria-label', 'placeholder']) {
      const from = 'data-en-' + attr;
      for (const el of document.querySelectorAll('[' + from + ']')) el.setAttribute(attr, el.getAttribute(from));
    }
  }
  const button = document.getElementById('docLanguage');
  button.textContent = en ? '中文' : 'English';
  button.lang = en ? 'zh-CN' : 'en';
  button.title = en ? '切换到中文' : 'Switch to English';
  button.addEventListener('click', () => {
    const next = new URL(location.href);
    next.searchParams.set('lang', en ? 'zh' : 'en');
    location.assign(next.href);
  });

  const translations = new Map();
  return {
    en,
    t: (zh, english) => en ? english : zh,
    content: (original) => translations.get(original) ?? original,
    add(entries) {
      for (const [original, english] of Object.entries(entries)) translations.set(original, english);
    },
  };
})();
