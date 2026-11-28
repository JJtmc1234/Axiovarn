# L02-W09 HANDOFF

Done: scripts/check-tools.sh (owner L02-W09).
Open: W01 must add the `doctor` target to the top Makefile. Text:

    .PHONY: doctor
    doctor:
    	@CC='$(CC)' LD='$(LD)' MAKE='$(MAKE)' scripts/check-tools.sh

Then run `make doctor` and confirm the exit code. W14 reviews this script.
