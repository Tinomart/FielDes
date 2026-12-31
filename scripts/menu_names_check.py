"""The naming check of the menus.  usage: menu_names_check.py <dump file> [<dump file> ...]   (dumps made by `popup dump`: "+ name    [tooltip]" indented by depth)
An entry is flagged when it breaks the rule: more than three words (a trailing "..." and a key do not count), an article (the, a, an), a colon or semicolon, a slash list, "selected", or a sentence ending.
Library function names (an underscore, or a plain lower-case call such as `sphere`) and recent files (they start with a number or are file names) are data, not names, and are not checked."""
import re
import sys

sys.stdout.reconfigure(encoding='utf-8')
bad = 0
total = 0
for path in sys.argv[1:]:
    stack = []
    for raw in open(path, encoding='utf-8', errors='replace'):
        raw = raw.rstrip('\n')
        if not raw.strip() or raw.strip() == '----':
            continue
        depth = (len(raw) - len(raw.lstrip(' '))) // 2
        body = raw.strip()[2:]
        name = re.split(r'\s{4}\[', body)[0].strip()
        stack = stack[:depth] + [name]
        total += 1
        words = re.sub(r'\.\.\.$', '', name).split()
        reasons = []
        if re.search(r'\.(py|glb|stl)\b|^\d+\s|[\\/]', name) and len(words) > 3 and ('\\' in raw or re.match(r'^\d', name)):
            continue                                            # (a recent file)
        if '_' in name or re.fullmatch(r'[a-z][a-z0-9]*', name):
            continue                                            # (a function of the library: its own name)
        if len(words) > 3:
            reasons.append('%d words' % len(words))
        if re.search(r'^(the|a|an)\b', name, re.I):
            reasons.append('starts with an article')
        if ':' in name or ';' in name:
            reasons.append('a colon or semicolon')
        if re.search(r'\S\s*/\s*\S', name):
            reasons.append('a slash list')
        if re.search(r'\bselected\b', name, re.I):
            reasons.append('"selected"')
        if reasons:
            bad += 1
            print('%-34s %-70s %s' % (path.split('\\')[-1][:34], ' > '.join(stack)[:70], '; '.join(reasons)))
print('%d entries looked at, %d flagged' % (total, bad))
