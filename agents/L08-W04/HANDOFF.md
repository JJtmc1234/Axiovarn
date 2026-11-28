# L08-W04 HANDOFF

Case loader and 4 example cases are committed (77ee500). Open points:
- Unset ${AXV_ISO} leaves Case.unresolved; the runner (W05) must refuse such cases.
- fixture-pass.case expects tests/boot/fixtures/build/pass.img (W06 must produce that name or the case must change).
