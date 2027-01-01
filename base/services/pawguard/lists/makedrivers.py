#!/usr/bin/env python3
"""Turns the public LOLDrivers list into ours: python3 -I makedrivers.py drivers.json > known-drivers.txt

Get drivers.json from https://www.loldrivers.io/api/drivers.json (Apache License 2.0). Only fingerprints are in it.

Two kinds of line come out:
  3  made to do harm: gets locked up
  4  a real product's driver that attackers use, too. MSI Afterburner's and CPU-Z's are among them, so it is never
     locked up. Whoever installs it is asked, and the card says so.
The list calls some real products malicious because somebody misused them. Hence the rule below: a line gets a 3 only
if nobody we could be wrong about put their name on it."""
import json
import re
import sys

# What harmful ones write into the field for the maker: nothing, somebody else's name, or mimikatz's author
NOBODY = ('', 'Microsoft Corporation', 'gentilkiwi (Benjamin DELPY)', 'Windows (R) Win 7 DDK provider', 'Sense5 CORP')

levels = {}
with open(sys.argv[1], encoding='utf-8') as file:
    for driver in json.load(file):
        name = re.sub(r'[^A-Za-z0-9_.-]', '', (driver.get('Tags') or [''])[0])[:60] or 'driver'
        harm = driver['Category'].lower() == 'malicious' and str(driver['Verified']).lower() == 'true'
        for sample in driver['KnownVulnerableSamples']:
            digest = (sample.get('SHA256') or '').lower()
            if not re.fullmatch('[0-9a-f]{64}', digest):
                continue
            company = ((sample.get('ResearchEvidence') or {}).get('Company') or '').strip()
            level = 3 if harm and company in NOBODY else 4
            # The same file twice: the milder word counts
            if digest not in levels or level > levels[digest][0]:
                levels[digest] = (level, name)

if len(levels) < 1500:
    sys.exit('Only %d drivers, that can\'t be right' % len(levels))
sys.stdout.reconfigure(newline='\n')
for digest in sorted(levels):
    print(digest, levels[digest][0], ('LOLDrivers.' if levels[digest][0] == 3 else '') + levels[digest][1])
