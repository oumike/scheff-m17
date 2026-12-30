import unittest

from host_harness import COMMON, header, implementation, run_c


def program(body):
    return (COMMON + header("main/hostfile_scan.h") + implementation("main/hostfile_scan.c") + r"""
static char got[16][256];
static size_t got_n;
static void cb(const char *obj, size_t len, void *arg)
{
    (void)arg;
    assert(strlen(obj) == len);
    if (got_n < 16) snprintf(got[got_n], sizeof(got[0]), "%s", obj);
    got_n++;
}
static char objbuf[HOSTFILE_SCAN_OBJ_MAX];
""" + "\nint main(void) {\n" + body + "\nreturn 0;\n}\n")


DOC = r'''
static const char *doc =
    "{\"_metadata\": {\"name\": \"x\", \"list\": [{\"designator\": \"NOPE\"}]},\n"
    " \"reflectors\": [\n"
    "  {\"designator\": \"M17-002\", \"name\": \"a } b { \\\"q\\\" ]\", \"modules\": [\"A\", \"B\"],"
    "   \"extra\": {\"k\": [1, {\"n\": 2}]}},\n"
    "  {\"designator\": \"URF270\", \"modules\": []}\n"
    " ],\n"
    " \"after\": [{\"designator\": \"NOPE2\"}]}\n";
'''


class HostfileScanTests(unittest.TestCase):
    def test_splits_only_reflector_objects_in_any_chunking(self):
        run_c(program(DOC + r"""
            size_t n = strlen(doc);
            for (size_t step = 1; step <= n; step++) {
                hostfile_scan_t s;
                got_n = 0;
                hostfile_scan_init(&s, objbuf, cb, NULL);
                for (size_t i = 0; i < n; i += step) hostfile_scan_feed(&s, doc + i, i + step > n ? n - i : step);
                assert(got_n == 2 && s.objects == 2);
                assert(!strncmp(got[0], "{\"designator\": \"M17-002\"", 24));
                assert(strstr(got[0], "a } b {") && got[0][strlen(got[0]) - 1] == '}');
                assert(!strcmp(got[1], "{\"designator\": \"URF270\", \"modules\": []}"));
            }
        """))

    def test_skips_oversized_objects(self):
        run_c(program(r"""
            static char doc[3 * HOSTFILE_SCAN_OBJ_MAX];
            char *p = doc;
            p += sprintf(p, "{\"reflectors\": [{\"designator\": \"BIG\", \"name\": \"");
            memset(p, 'x', HOSTFILE_SCAN_OBJ_MAX); p += HOSTFILE_SCAN_OBJ_MAX;
            p += sprintf(p, "\"}, {\"designator\": \"OK\"}]}");
            hostfile_scan_t s;
            got_n = 0;
            hostfile_scan_init(&s, objbuf, cb, NULL);
            hostfile_scan_feed(&s, doc, strlen(doc));
            assert(got_n == 1 && !strcmp(got[0], "{\"designator\": \"OK\"}"));
        """))


if __name__ == "__main__":
    unittest.main()
