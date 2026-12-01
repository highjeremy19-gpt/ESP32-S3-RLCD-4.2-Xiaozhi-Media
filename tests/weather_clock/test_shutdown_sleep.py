"""Model IDF 6.0's timer ownership against the production shutdown call order."""
from pathlib import Path
import re
import unittest

source = (Path(__file__).resolve().parents[2] /
          "components/system/power_mgr/power_mgr.c").read_text(encoding="utf-8")
start = source.index("void power_mgr_off(int origin)")
opening = source.index("{", start)
end, depth = opening + 1, 1
while depth:
    depth += (source[end] == "{") - (source[end] == "}")
    end += 1
calls = re.findall(r"\b(esp_pm_configure|wake_src_set)\s*\(", source[opening:end])


class ShutdownSleepTest(unittest.TestCase):
    def check_transition(self, automatic_sleep):
        timer = automatic_sleep  # Enabled and owned by esp_pm_configure(true).
        ext1 = False
        for call in calls:
            if call == "wake_src_set":
                timer = False  # ESP_SLEEP_WAKEUP_ALL, then EXT1.
                ext1 = True
            else:
                if automatic_sleep:
                    self.assertTrue(timer, "PM removes TIMER in a critical section; "
                                    "clearing it first reaches the unsafe error logger")
                    timer = False
                automatic_sleep = False
        self.assertTrue(ext1)
        self.assertFalse(timer)
        self.assertFalse(automatic_sleep)

    def test_battery_wallpaper_to_deep_sleep(self):
        self.check_transition(True)

    def test_usb_wallpaper_to_deep_sleep(self):
        self.check_transition(False)


if __name__ == "__main__":
    unittest.main()
