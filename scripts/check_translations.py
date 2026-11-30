#!/usr/bin/env python3
"""Audit all Qt catalogs against the application sources. Requires Qt Linguist tools.

Default: check TS coverage, formatting tokens and the shipped QM files.
--update: add new source keys as unfinished (never invent or erase translations).
--release: validate TS files and rebuild the shipped QM files.
"""
import argparse
import copy
from collections import Counter
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
I18N = ROOT / 'i18n'
RUNTIME = ROOT / 'resources/translations/app'
TOKENS = re.compile(r'%L?(?:[1-9]\d*|n)|%[hpr%]|</?(?:qt|p|a|b|i|br|code|strong|span)(?:\s[^<>]*)?\s*/?>|\(\*[^)\n]*\)|`[^`\n]+`|\bCONFIRM\b')


def text(element):
    """Qt encodes CR and some other characters as mixed-content <byte/> nodes."""
    if element is None:
        return ''
    result = element.text or ''
    for node in element:
        if node.tag == 'byte':
            raw = node.attrib['value']
            result += chr(int(raw[1:], 16) if raw.startswith('x') else int(raw))
        else:
            result += text(node)
        result += node.tail or ''
    return result


def messages(root):
    result = {}
    for context in root.findall('context'):
        name = context.findtext('name')
        for msg in context.findall('message'):
            key = (name, text(msg.find('source')), text(msg.find('comment')))
            result[key] = msg
    return result


def forms(msg):
    tr = msg.find('translation')
    if tr is None or tr.get('type') in ('unfinished', 'vanished', 'obsolete'):
        return []
    return [text(x) for x in tr.findall('numerusform')] if msg.get('numerus') == 'yes' else [text(tr)]


def add_missing(root, required):
    existing = messages(root)
    contexts = {c.findtext('name'): c for c in root.findall('context')}
    for key, template in required.items():
        if key in existing:
            continue
        name = key[0]
        if name not in contexts:
            contexts[name] = ET.SubElement(root, 'context')
            ET.SubElement(contexts[name], 'name').text = name
        msg = copy.deepcopy(template)
        tr = msg.find('translation')
        if tr is not None:
            msg.remove(tr)
        ET.SubElement(msg, 'translation', type='unfinished')
        contexts[name].append(msg)


def run():
    ap = argparse.ArgumentParser(description=__doc__)
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--check', action='store_true')
    mode.add_argument('--update', action='store_true')
    mode.add_argument('--release', action='store_true')
    args = ap.parse_args()
    locales = re.findall(r'\{QStringLiteral\("([a-z]{2}_[A-Z]{2})"\),',
                         (ROOT / 'src/ui/LanguageManager.cpp').read_text(encoding='utf-8'))
    manifest = {e.text for e in ET.parse(RUNTIME / 'app_translations.qrc').findall('.//file')}
    if not locales or manifest != {f'app_{lang}.qm' for lang in locales}:
        raise SystemExit('LanguageManager and the embedded QM manifest disagree')
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        template = tmp / 'source.ts'
        subprocess.run(['lupdate', str(ROOT / 'src'), '-extensions', 'cpp,h,cxx,cc,hpp,mm,ui,qml',
                        '-locations', 'none', '-ts', str(template)], check=True)
        required = messages(ET.parse(template))
        problems = []
        for lang in locales:
            ts = I18N / f'app_{lang}.ts'
            qm = RUNTIME / f'app_{lang}.qm'
            if args.update:
                root = ET.parse(ts).getroot() if ts.exists() else ET.Element('TS', version='2.1', language=lang)
                add_missing(root, required)
                intermediate = tmp / 'update.ts'
                ET.ElementTree(root).write(intermediate, encoding='utf-8', xml_declaration=True)
                subprocess.run(['lconvert', '-i', str(intermediate), '-o', str(ts)], check=True)
                continue
            tree = ET.parse(ts)
            if tree.getroot().get('language') != lang:
                problems.append(f'{lang}: wrong TS language')
            catalog = messages(tree)
            if args.release:
                compiled = tmp / qm.name
                subprocess.run(['lrelease', '-silent', '-nounfinished', str(ts), '-qm', str(compiled)], check=True)
            else:
                compiled = qm
            binary = messages(ET.fromstring(subprocess.check_output(['lconvert', '-i', str(compiled), '-of', 'ts', '-o', '-'])))
            failures = 0
            for key, template_msg in required.items():
                vals = forms(catalog[key]) if key in catalog else []
                reason = None
                if not vals or not all(v.strip() for v in vals):
                    reason = 'missing or unfinished translation'
                elif any(Counter(TOKENS.findall(v)) != Counter(TOKENS.findall(key[1])) for v in vals):
                    reason = 'changed placeholder, markup, code or file filter'
                elif catalog[key].get('numerus') != template_msg.get('numerus'):
                    reason = 'wrong plural flag'
                elif key not in binary or forms(binary[key]) != vals:
                    reason = 'shipped QM differs from TS (including plural forms)'
                if reason:
                    failures += 1
                    if failures <= 5:
                        problems.append(f'{lang}: {reason}: {key[0]} / {key[1][:75]!r}')
            print(f'{lang}: {len(required)-failures}/{len(required)}')
        if problems:
            print('\n'.join(problems), file=sys.stderr)
            return 1
        if args.release:
            # Replace release resources only after *every* language passes.
            for lang in locales:
                name = f'app_{lang}.qm'
                (RUNTIME / name).write_bytes((tmp / name).read_bytes())
    return 0


if __name__ == '__main__':
    sys.exit(run())
