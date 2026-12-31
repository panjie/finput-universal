"""Build full Finput resources from the pinned Windows release inputs."""
import argparse
import gzip
import hashlib
from http.client import IncompleteRead
import time
import json
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
from urllib.request import urlopen
from urllib.parse import unquote
import zipfile

HERE = Path(__file__).resolve().parent
RES = HERE.parent/'resources'
DICT = RES/'dicts'
SOURCES = json.loads((HERE/'sources.json').read_text())
WEIGHTS = [name for name in SOURCES if name.endswith(('.bin', '.safetensors'))]
BASE_SHA = '84568df41230d1b069d1741a65fdf26b6974b673bbf03ae6ad54359e33c1425e'


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024*1024), b''):
            h.update(chunk)
    return h.hexdigest()


def verify(path, expected):
    if digest(path) != expected:
        raise ValueError(f'SHA-256 mismatch: {path}')


def obtain(cache, names, download, imports=None):
    cache.mkdir(parents=True, exist_ok=True)
    missing = []
    for name in names:
        dst = cache/name
        src = SOURCES[name]
        if imports and not dst.exists():
            # Browsers often rename release files.
            prefix = unquote(src['url'].split('/')[-1])
            if name == 'mozc.tar.gz':
                prefix = 'mozc-'+prefix+'.tar.gz'
            for candidate in [imports/name, imports/prefix]:
                if candidate.is_file():
                    verify(candidate, src['sha256'])
                    with tempfile.TemporaryDirectory(dir=cache) as tmp:
                        part = Path(tmp)/name
                        shutil.copyfile(candidate, part)
                        verify(part, src['sha256'])
                        part.replace(dst)
                    break
        if dst.exists():
            verify(dst, src['sha256'])
        elif download:
            print('Downloading', name, flush=True)
            with tempfile.TemporaryDirectory(dir=cache) as work:
                part = Path(work)/name
                for attempt in range(3):
                    try:
                        with urlopen(src['url'], timeout=90) as response, part.open('wb') as out:
                            shutil.copyfileobj(response, out)
                        verify(part, src['sha256'])
                        break
                    except (OSError, IncompleteRead, ValueError) as error:
                        if attempt == 2:
                            raise
                        print(f'Retrying {name}: {error}', flush=True)
                        time.sleep(2 ** attempt)
                part.replace(dst)
        else:
            missing.append(name)
    if missing:
        raise FileNotFoundError('Missing verified inputs in '+str(cache)+': '+', '.join(missing))


def categories(cache, dst):
    rows = set()
    for country in json.loads((cache/'countries.json').read_text()):
        if country.get('independent'):
            for code, lang in [('zho', 'zh'), ('jpn', 'ja')]:
                names = country['translations'].get(code, {})
                if names.get('official') and names['official'] != names.get('common'):
                    rows.add(lang+'\t'+names['official'])
    with gzip.open(cache/'cedict.gz', 'rt', encoding='utf8') as stream:
        for line in stream:
            match = re.match(r'^\S+ (\S+) \[', line)
            if match and '(idiom)' in line:
                rows.add('zh\t'+match[1])
    for file in ['JapaneseExpressions.tsv', 'JapanesePhrases.tsv']:
        for line in (DICT/file).read_text().splitlines():
            if re.match(r'^[^#@\t][^\t]*\t', line):
                rows.add('ja\t'+line.split('\t')[0])
    dst.write_text(''.join(row+'\n' for row in sorted(rows)))


def build(cache, work, out):
    # Compile each original Main separately, without NuGet package dependencies.
    sdk = subprocess.check_output(['dotnet', '--list-sdks'], text=True)
    majors = [int(v) for v in re.findall(r'^(\d+)\.', sdk, re.M) if int(v) >= 8]
    if not majors:
        raise RuntimeError('Install dotnet-sdk (8 or newer) to compile dictionary builders')
    framework = f'net{max(majors)}.0'
    (work/'NuGet.Config').write_text('<configuration><packageSources><clear/></packageSources></configuration>')
    for source in (HERE/'builders').glob('Build*.cs'):
        project = work/source.stem
        project.mkdir()
        shutil.copy(source, project)
        (project/'builder.csproj').write_text(
            '<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><OutputType>Exe</OutputType>'
            f'<TargetFramework>{framework}</TargetFramework></PropertyGroup></Project>')
        subprocess.run(['dotnet', 'build', '-c', 'Release', '--nologo',
                        '-p:DisableTransitiveFrameworkReferenceDownloads=true'], cwd=project, check=True)

    def run(name, *args):
        dll = work/('Build'+name)/'bin/Release'/framework/'builder.dll'
        subprocess.run(['dotnet', dll, *args], check=True)

    with zipfile.ZipFile(cache/'rime-wanxiang-base.zip') as z:
        for stem in 'zi jichu duoyin cuoyin mingren yiren diming'.split():
            z.extract(f'dicts/{stem}.dict.yaml', work)
    run('ChineseDictionary', work/'dicts', 'v18.2.4', out/'finput_zh_zi.dict.yaml',
        out/'finput_zh_wanxiang.dict.yaml')
    cats = out/'finput_completion_categories.tsv'
    categories(cache, cats)
    shutil.copy(DICT/'finput_zh_it.dict.yaml', out)
    run('PinyinIndex', out, out/'finput_zh_prediction.tsv', cats)

    with tarfile.open(cache/'mozc.tar.gz') as archive:
        for entry in archive:
            match = re.fullmatch(r'mozc-[0-9a-f]+/src/data/(dictionary_oss|dictionary_manual)/([^/]+)', entry.name)
            if entry.isfile() and match:
                folder = work/match[1]
                folder.mkdir(exist_ok=True)
                with archive.extractfile(entry) as src, (folder/match[2]).open('wb') as dst:
                    shutil.copyfileobj(src, dst)
    base = work/'base.bin'
    run('JapaneseModel', work/'dictionary_oss', base, work/'dictionary_manual')
    verify(base, BASE_SHA)
    lattice = out/'finput-ja-v1.bin'
    run('JapaneseModel', '--merge', base, lattice, DICT/'japanese_it.tsv',
        DICT/'japanese_modern.tsv', DICT/'JapaneseExpressions.tsv')
    with zipfile.ZipFile(cache/'kanjidic2.json.zip') as z:
        kanji = z.extract('kanjidic2-en-3.6.2.json', work)
    run('JapaneseDictionary', lattice, out/'finput_japanese.dict.yaml', kanji,
        cache/'mozc-symbol.tsv', out/'finput_japanese_symbols.txt',
        RES/'lua/finput_kana.lua', DICT/'JapanesePhrases.tsv')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, default=Path('build/downloads'))
    parser.add_argument('--out', type=Path, default=Path('build/full-input'))
    parser.add_argument('--import-dir', type=Path, help='directory of browser downloads')
    parser.add_argument('--download', action='store_true')
    parser.add_argument('--check', action='store_true', help='only verify sources')
    parser.add_argument('--weights-only', action='store_true')
    args = parser.parse_args()
    cache, out = args.cache.resolve(), args.out.resolve()
    obtain(cache, WEIGHTS if args.weights_only else SOURCES, args.download, args.import_dir)
    if args.check:
        return
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
        work = Path(tmp)
        stage = work/'data'
        stage.mkdir()
        if not args.weights_only:
            build(cache, work, stage)
        for name in WEIGHTS:
            shutil.copy(cache/name, stage)
        for path in stage.iterdir():
            path.replace(out/path.name)


if __name__ == '__main__':
    try:
        main()
    except (OSError, IncompleteRead, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error))
