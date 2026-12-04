import english from './document-en.json' with { type: 'json' };

// Return translations only for text the reader can already see, and only while
// the corresponding source field still matches the version that was translated.
export function withEnglish(path, result, url) {
  if (url.searchParams.get('lang') !== 'en') return result;
  const translations = Object.create(null);
  function fields(row, keys) {
    if (!row) return;
    for (const key of keys) {
      const text = row[key];
      if (typeof text === 'string' && Object.hasOwn(english, text)) translations[text] = english[text];
    }
  }
  if (path === '/api/outline') {
    for (const book of result.books) fields(book, ['title']);
    const outline = result.outline;
    fields(outline, ['title']);
    for (const era of outline?.timeline?.eras || []) fields(era, ['name']);
    for (const row of outline?.timeline?.rows || []) {
      fields(row, ['name']);
      for (const card of row.cards) fields(card, ['title', 'tag', 'body']);
    }
    for (const lane of outline?.lanes || []) {
      fields(lane, ['name', 'note']);
      for (const step of lane.steps) fields(step, ['title', 'tag', 'body']);
    }
  } else if (path === '/api/story' || path === '/api/design') {
    const keys = path === '/api/story'
      ? ['title', 'goal', 'enemies', 'body', 'handoff'] : ['name', 'side', 'look', 'body', 'refs'];
    for (const row of result.rows) fields(row, keys);
  } else return result;
  return { ...result, translations };
}
