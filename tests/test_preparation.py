# SPDX-License-Identifier: MIT
"""Title-specific REL preparation uses shared original-disc extraction."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
import echoes


class Preparation(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.disc = self.root/'original.iso'
        self.disc.write_bytes(b'original source fixture')
        self.prepared = {'header': b'header', 'dol': b'DOL', 'apploader': b'apploader'}

    def test_shared_regions_and_title_rels_reach_existing_output_contract(self):
        out = self.root/'prepared'
        with patch.object(echoes.workflow, 'read_original_disc', return_value=self.prepared) as read, \
             patch.object(echoes, 'retail_rels', return_value={'test.rel': b'retail-module'}) as rels:
            self.assertEqual(echoes.prepare(self.disc, out, include_rels=True), out/'main.dol')
            read.assert_called_once_with(self.disc, echoes.PROFILE)
            self.assertEqual(rels.call_args.args[1], b'header')
        self.assertEqual((out/'main.dol').read_bytes(), b'DOL')
        self.assertEqual((out/'apploader.img').read_bytes(), b'apploader')
        self.assertEqual((out/'retail-rels/test.rel').read_bytes(), b'retail-module')
        self.assertTrue((out/'retail-rels/identity.json').is_file())
        self.assertEqual(self.disc.read_bytes(), b'original source fixture')

    def test_rel_conflict_rejects_before_publishing_boot_regions(self):
        out = self.root/'prepared'
        rel = out/'retail-rels/test.rel'
        rel.parent.mkdir(parents=True)
        rel.write_bytes(b'existing-data')
        with patch.object(echoes.workflow, 'read_original_disc', return_value=self.prepared), \
             patch.object(echoes, 'retail_rels', return_value={'test.rel': b'different-data'}), \
             self.assertRaises(FileExistsError):
            echoes.prepare(self.disc, out, include_rels=True)
        self.assertFalse((out/'main.dol').exists())
        self.assertFalse((out/'apploader.img').exists())
        self.assertEqual(rel.read_bytes(), b'existing-data')

    def test_standard_extraction_does_not_require_retail_rel_discovery(self):
        with patch.object(echoes.workflow, 'read_original_disc', return_value=self.prepared), \
             patch.object(echoes, 'retail_rels') as rels:
            echoes.prepare(self.disc, self.root/'prepared')
            rels.assert_not_called()


if __name__ == '__main__':
    unittest.main()
