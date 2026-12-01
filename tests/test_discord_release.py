"""The Discord release announcement (scripts/discord_release.py)."""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import discord_release  # noqa: E402

URL = "https://github.com/sol-browser/sol/releases/tag/v0.12.2"
BODY = ("### Reddit in the sidebar.\r\n\r\n- **Reddit:** a pinned tab shows a dot when you have new\r\n"
        "  notifications, like WhatsApp.\r\n\r\n### Fixes\r\n\r\n- First fix that is\r\n  wrapped.\r\n- Second fix\r\n\r\n"
        "<!-- Keep every attached file.\r\n     Removing one breaks updates. -->\r\n")


class DiscordReleaseTest(unittest.TestCase):
    def release(self, body=BODY):
        return {"tag_name": "v0.12.2", "name": "Sol 0.12.2", "body": body, "published_at": "2026-12-01T12:00:00Z",
                "html_url": URL}

    def test_notes_have_headings_joined_lines_and_no_comments(self):
        self.assertEqual(discord_release.clean_notes(BODY),
                         "## Reddit in the sidebar.\n\n"
                         "- **Reddit:** a pinned tab shows a dot when you have new notifications, like WhatsApp.\n\n"
                         "## Fixes\n\n- First fix that is wrapped.\n- Second fix")

    def test_embed_is_title_link_and_notes(self):
        body = discord_release.payload(self.release())
        embed = body["embeds"][0]
        self.assertEqual(embed["title"], "Sol 0.12.2")
        self.assertEqual(embed["url"], URL)
        self.assertEqual(embed["color"], 0x4F545C)
        self.assertTrue(embed["description"].startswith("## Reddit in the sidebar."))
        self.assertNotIn("fields", embed)
        self.assertEqual(body["allowed_mentions"], {"parse": []})
        self.assertNotIn(".exe", str(body))

    def test_long_notes_are_cut_with_a_link(self):
        embed = discord_release.payload(self.release("- item\n" * 2000))["embeds"][0]
        self.assertLessEqual(len(embed["description"]), discord_release.DESCRIPTION_LIMIT)
        self.assertTrue(embed["description"].endswith(f"[Full notes on GitHub]({URL})"))

    def test_empty_notes_still_link(self):
        embed = discord_release.payload(self.release(""))["embeds"][0]
        self.assertIn(URL, embed["description"])


if __name__ == "__main__":
    unittest.main()
