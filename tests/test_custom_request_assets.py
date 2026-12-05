"""The dedicated requests share stock eligibility and stats, but never reuse a stock delivery pathname."""
from pathlib import Path
import tempfile
import unittest

import call_weapons as cw
import custom_request_assets
import custom_request_names as names
import custom_requests as custom
import dsgo
import gamedir


class RequestRows(unittest.TestCase):
    def test_indices_on_upgrade_retire_and_reinstall(self):
        old = ['MyOtherMod', *cw.IDS, *cw.pw.IDS, *cw.zw.IDS, 'AnotherMod']
        plan = cw.plan_rows(old)
        self.assertEqual(plan.appended, list(custom.IDS))
        self.assertEqual(len(custom.IDS), 94)
        for i, cid in enumerate(custom.IDS):
            self.assertEqual(plan.at[cid], len(old) + i)
        retired = old + [cw.retired_id(cid) for cid in custom.IDS] + ['LaterMod']
        again = cw.plan_rows(retired)
        self.assertEqual(again.appended, [])
        self.assertEqual(plan.at, again.at)

    def test_real_stock_all_languages_and_restore(self):
        game = gamedir.find()
        if not game or not (Path(game) / 'Root.cpk').is_file():
            self.skipTest('stock EDF6 assets unavailable')
        read = lambda p: cw.stock(game, p)
        original = {rel: read(rel) for rel in cw.SHARED}
        docs = {rel: dsgo.parse(data) for rel, data in original.items()}
        rows = cw._rows(docs[cw.TABLE], cw.TABLE)
        ids = {r.items[0].upper(): i for i, r in enumerate(rows)}
        files = {}
        all_names = set()
        for cid, req in custom.BY_ID.items():
            idx = ids[req.token]
            source = rows[idx]
            row = cw._custom_table_row(source, cid)
            self.assertEqual(row.items[:2], [cid, 'app:/weapon/' + cid.lower() + '.sgo'])
            self.assertEqual(row.items[3], 0)
            self.assertNotIn(row.items[5], (0, 1, 3))
            self.assertEqual(dsgo.to_py(row)[6:], dsgo.to_py(source)[6:])
            self.assertEqual((row.items[2], row.items[4]), (source.items[2], source.items[4]))
            rows.append(row)
            generated = custom_request_assets.build(req, read)
            files.update(generated)
            w, obj = cw._custom_files(cid, req)
            alias = 'app:/' + obj.lower()
            actual = dsgo.parse(generated[w]).root
            stock = dsgo.parse(read('WEAPON/' + req.file)).root
            self.assertEqual(actual.get('Ammo_CustomParameter').items[4].items[2], alias)
            self.assertIn(alias, actual.get('resource').items)
            self.assertEqual(generated[obj], read('OBJECT/' + req.vehicle))
            # Compare every parameter and nested star curve after normalizing the intentional path/name changes.
            stock_path = stock.get('Ammo_CustomParameter').items[4].items[2]
            actual.get('Ammo_CustomParameter').items[4].items[2] = stock_path
            refs = actual.get('resource').items
            refs[:] = [stock_path if value == alias else value for value in refs]
            for lang, rel in zip(cw.LANGS, cw.TEXTS):
                text = cw._rows(docs[rel], rel)
                template = text[idx]
                clone = cw._custom_text_row(template, cid, lang)
                expected = names.display_name(lang, custom.family_of(req))
                field = 'name.' + lang.lower()
                self.assertEqual(actual.get(field), expected)
                actual.set(field, stock.get(field))
                self.assertEqual(clone.items[0], expected)
                self.assertEqual(dsgo.to_py(clone)[2:], dsgo.to_py(template)[2:])
                text.append(clone)
                all_names.add((lang, expected))
            self.assertEqual(dsgo.to_py(actual), dsgo.to_py(stock))
        self.assertEqual(len(all_names), 3 * len(cw.LANGS))
        files.update({rel: dsgo.compact(doc) for rel, doc in docs.items()})
        self.assertTrue(set(files) - set(cw.SHARED) <= set(cw.our_sgos()))
        # Exercise the production retire() against the generated stock-plus-custom tables.
        with tempfile.TemporaryDirectory() as fixture:
            for rel, data in files.items():
                path = Path(fixture, 'Mods', rel)
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
            restored, removed = cw.retire(fixture, delete_rows=True)
            self.assertEqual(removed, list(custom.IDS))
            for rel in cw.SHARED:
                self.assertEqual(dsgo.to_py(dsgo.parse(restored[rel]).root),
                                 dsgo.to_py(dsgo.parse(original[rel]).root))
            preserved, removed = cw.retire(fixture, delete_rows=False)
            self.assertFalse(removed)
            self.assertEqual(cw.row_ids(preserved[cw.TABLE])[-94:], [cw.retired_id(cid) for cid in custom.IDS])


if __name__ == '__main__':
    unittest.main()
