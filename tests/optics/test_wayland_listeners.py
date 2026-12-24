"""Wayland listener coverage must reject designated null callbacks."""

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import check_listeners as gate


class ListenerContract(unittest.TestCase):
    def test_callback_required(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            backend = root / gate.BACKEND_DIR
            backend.mkdir(parents=True)
            contract = root / gate.CONTRACT_REL
            contract.parent.mkdir(parents=True)
            contract.write_text('[interface.wl_callback]\nevents = ["done"]\n')
            for value in ("nullptr", "NULL", "0", "(void *)0", "on_done", "&on_done"):
                with self.subTest(value=value):
                    (backend / "listener.c").write_text(
                        "static const struct wl_callback_listener listener = {"
                        f".done = /* completion */ {value},"
                        "};"
                    )
                    errors = gate.check_listeners(root)
                    if value.endswith("on_done"):
                        self.assertEqual(errors, [])
                    else:
                        self.assertTrue(any("'done'" in error for error in errors), errors)


if __name__ == "__main__":
    unittest.main()
