"""Regression checks for SPR R2 adaptive triggers with the RenHDrum bridge."""

from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]


class RenHDrumTriggerRegression(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.input_c = (ROOT / "runtime/input.c").read_text(encoding="utf-8")
        cls.ov_input = (ROOT / "runtime/ov_input.c").read_text(encoding="utf-8")
        cls.bridge = (ROOT / "runtime/renhdrum_recomp_bridge_win.c").read_text(encoding="utf-8")

    def test_original_spr_r2_behavior_is_present(self):
        self.assertIn('!strcmp(v, "strong") ? 2 : !strcmp(v, "light") ? 1 : 0', self.input_c)
        self.assertIn("#define DS5_BUZZ_HZ 30", self.input_c)
        self.assertIn("float base = (level == 2 ? 70 : 35) * strength, top = level == 2 ? 255 : 150;", self.input_c)
        self.assertIn("float kick = now < rumble_until ? (rumble_lo > rumble_hi ? rumble_lo : rumble_hi) / 65535.0f : 0;", self.input_c)
        self.assertIn("if (!amp && pad != ds5_pad) return", self.input_c)
        self.assertNotIn("if (rh_adaptive_triggers_active(pad)) {\n        if (ds5_pad", self.input_c)

    def test_bridge_serializes_spr_trigger_output(self):
        self.assertIn("int rh_host_trigger_effect(void *pad, const uint8_t *effect11);", (ROOT / "runtime/renhdrum_recomp_bridge.h").read_text())
        self.assertIn("slot->host_trigger_owned[is_right]", self.bridge)
        self.assertIn("AcquireSRWLockExclusive(&slot->tri_lock);", self.bridge)
        self.assertIn("sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);", self.bridge)
        self.assertIn("memcpy(slot->bt_effect[is_right], effect11, 11);", self.bridge)

    def test_hd_rumble_updates_trigger_feedback_without_sdl_dispatch(self):
        self.assertIn("if (hd_claimed) {", self.ov_input)
        self.assertIn("input_rumble_feedback(lo, hi, on ? RUMBLE_MS : 0);", self.ov_input)
        self.assertIn("rumble_update(now, hd_claimed);", self.ov_input)
        self.assertIn("void input_rumble_feedback(uint16_t low, uint16_t high, uint32_t ms)", self.input_c)

    def test_trigger_diagnostics_are_transition_based(self):
        self.assertIn("SPR R2 adaptive trigger mode %s", self.input_c)
        self.assertIn("SPR R2 adaptive trigger active (%s)", self.input_c)
        self.assertIn("SPR R2 adaptive trigger released", self.input_c)
        self.assertIn("SPR R2 trigger ownership %s", self.bridge)


if __name__ == "__main__":
    unittest.main()
