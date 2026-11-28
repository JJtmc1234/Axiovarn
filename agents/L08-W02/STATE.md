# L08-W02 STATE
- Task (from L08): tests/boot/axv_parse.py + test_axv_parse.py (T004 marker parser)
- Status: implemented, 26 unit tests pass, reported to L08
- Interface: parse(text|bytes, expect_suites=None)->Result; Result.ok/.suites/.problems/.to_dict(); SuiteResult .complete .pass_n .fail_n .skip_n .cases[list of dicts]
- CLI: axv_parse.py [--json] [--expect S] log ; exit 0 ok / 1 not ok / 2 IO
