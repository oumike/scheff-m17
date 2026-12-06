import unittest

from host_harness import COMMON, header, implementation, run_c


class OtaLogicTests(unittest.TestCase):
    def test_release_tag_parsing_and_comparison(self):
        run_c(COMMON + header("main/ota_logic.h") + implementation("main/ota_logic.c") + r"""
int main(void) {
    assert(ota_tag_is_newer("0.1.0", "v0.1.1"));
    assert(ota_tag_is_newer("0.1.0", "v0.10.0"));
    assert(ota_tag_is_newer("0.9.9", "1.0.0"));
    assert(!ota_tag_is_newer("0.1.0", "v0.1.0"));
    assert(!ota_tag_is_newer("0.2.0", "v0.1.9"));
    assert(!ota_tag_is_newer("0.1.0", "v0.2.0-rc1"));
    assert(!ota_tag_is_newer("0.1.0-dirty", "v9.0.0"));
    assert(!ota_tag_is_newer("0.1.0", "v0.2"));
    char tag[24];
    assert(ota_tag_from_location("https://github.com/oumike/scheff-m17/releases/tag/v0.2.0", tag, sizeof(tag)));
    assert(!strcmp(tag, "v0.2.0"));
    assert(ota_tag_from_location("/oumike/scheff-m17/releases/tag/0.2.0?x=1", tag, sizeof(tag)));
    assert(!strcmp(tag, "0.2.0"));
    assert(!ota_tag_from_location("https://github.com/oumike/scheff-m17/releases", tag, sizeof(tag)) && !tag[0]);
    assert(!ota_tag_from_location("https://github.com/x/releases/tag/nightly", tag, sizeof(tag)) && !tag[0]);
    assert(!ota_tag_from_location(NULL, tag, sizeof(tag)) && !tag[0]);
    assert(!ota_tag_from_location("/releases/tag/v1.2.3", tag, 4) && !tag[0]);
    return 0;
}
""")


if __name__ == "__main__":
    unittest.main()
