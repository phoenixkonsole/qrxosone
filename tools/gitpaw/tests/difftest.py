#!/usr/bin/env python3
"""Differential test of GitPaw's git (gitpaw-server --git) against git itself.

Builds scenario repositories with real git, runs the same command lines GitHub Desktop runs with
both, and compares stdout and exit code (stderr only where Desktop parses it). Usage:

    difftest.py GITPAW_SERVER_HOST_BINARY [filter]

Each case: (scenario, argv, options). Outputs that legitimately differ (timestamps of the moment,
object ids of new commits) are compared after the case's normaliser.
"""
import os, re, shutil, subprocess, sys, tempfile

GP = sys.argv[1]
FILTER = sys.argv[2] if len(sys.argv) > 2 else ''
ROOT = tempfile.mkdtemp(prefix='gitpaw-diff-')
ENV = dict(os.environ, GIT_AUTHOR_NAME='Paw Tester', GIT_AUTHOR_EMAIL='paw@example.com',
           GIT_COMMITTER_NAME='Paw Tester', GIT_COMMITTER_EMAIL='paw@example.com',
           GIT_AUTHOR_DATE='1767225600 +0100', GIT_COMMITTER_DATE='1767225600 +0100',
           HOME=ROOT, GITPAW_HOME=ROOT, LANG='C', LC_ALL='C', GIT_CONFIG_NOSYSTEM='1',
           GIT_TERMINAL_PROMPT='0')


def sh(cwd, *cmd, input=None):
    return subprocess.run(cmd, cwd=cwd, env=ENV, input=input, capture_output=True, check=True)


def g(cwd, *args, input=None):
    return sh(cwd, 'git', *args, input=input)


def write(path, data, mode='w'):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, mode) as f:
        f.write(data)


def scenario(name):
    d = os.path.join(ROOT, name)
    if os.path.isdir(d):
        return d
    os.makedirs(d)
    g(d, 'init', '-q', '-b', 'main')
    g(d, 'config', 'core.autocrlf', 'false')
    if name == 'empty':
        return d
    write(f'{d}/README.md', 'hello\nworld\n')
    write(f'{d}/src/main.c', 'int main(void) {\n    return 0;\n}\n')
    write(f'{d}/src/util.c', ''.join(f'line {i}\n' for i in range(100)))
    write(f'{d}/bin.dat', '\0\1\2\3binary\0', 'w')
    write(f'{d}/Umläut ä.txt', 'äöü\n')
    g(d, 'add', '-A')
    g(d, 'commit', '-q', '-m', 'Initial commit\n\nWith a body line.')
    write(f'{d}/src/main.c', 'int main(void) {\n    return hello_world(42);\n}\n')
    g(d, 'commit', '-q', '-am', 'Second: call hello_world')
    g(d, 'tag', 'v1.0')
    g(d, 'tag', '-a', 'v1.1', '-m', 'annotated')
    g(d, 'branch', 'feature')
    if name in ('clean',):
        return d
    if name in ('dirty', 'upstream'):
        write(f'{d}/README.md', 'hello\nWORLD\nmore\n')               # modified, unstaged
        write(f'{d}/src/util.c', ''.join(f'line {i}\n' for i in range(100) if i != 50) + 'end\n')
        g(d, 'add', 'src/util.c')                                     # staged
        write(f'{d}/src/util.c', open(f'{d}/src/util.c').read() + 'more\n')   # and modified again
        os.remove(f'{d}/bin.dat')                                     # deleted
        g(d, 'mv', 'Umläut ä.txt', 'renamed ü.txt')                   # renamed in index
        write(f'{d}/new/dir/a.txt', 'new file\n')                     # untracked in a dir
        write(f'{d}/top.txt', 'untracked top\n')
        write(f'{d}/added.txt', 'added\n'); g(d, 'add', 'added.txt')  # added
    if name == 'upstream':
        bare = d + '.git'
        g(ROOT, 'clone', '-q', '--bare', d, bare)
        g(d, 'remote', 'add', 'origin', bare)
        g(d, 'fetch', '-q', 'origin')
        g(d, 'branch', '-q', '--set-upstream-to=origin/main', 'main')
        g(d, 'stash', '-q', '-u')
        write(f'{d}/ahead.txt', 'ahead\n'); g(d, 'add', 'ahead.txt'); g(d, 'commit', '-q', '-m', 'ahead 1')
        g(d, 'stash', 'pop', '-q')
    if name == 'pick':
        g(d, 'checkout', '-q', 'feature')
        write(f'{d}/feat.txt', 'feature file\n'); g(d, 'add', '-A'); g(d, 'commit', '-q', '-m', 'add feat.txt')
        g(d, 'checkout', '-q', 'main')
        write(f'{d}/main.txt', 'main file\n'); g(d, 'add', '-A'); g(d, 'commit', '-q', '-m', 'add main.txt')
    if name == 'conflict':
        g(d, 'checkout', '-q', 'feature')
        write(f'{d}/README.md', 'hello\nfeature\n'); write(f'{d}/feat.txt', 'f\n')
        g(d, 'add', '-A'); g(d, 'commit', '-q', '-m', 'feature change')
        g(d, 'checkout', '-q', 'main')
        write(f'{d}/README.md', 'hello\nmain\n')
        g(d, 'commit', '-q', '-am', 'main change')
        subprocess.run(['git', 'merge', 'feature'], cwd=d, env=ENV, capture_output=True)
    return d


def run(cmd, cwd, args, input):
    full = cmd + args
    p = subprocess.run(full, cwd=cwd, env=dict(ENV, GITPAW_STDIN='1' if input is not None else ''),
                       input=input, capture_output=True, stdin=None if input is not None else subprocess.DEVNULL)
    return p.returncode, p.stdout, p.stderr


CASES = []


def first_line(o):
    # git's commit summary has diffstat lines Desktop does not read; the state part stays
    head, sep, state = o.partition(b'\n--state--\n')
    return head.split(b'\n')[0] + sep + state


def no_status_lines(o):
    head, sep, state = o.partition(b'\n--state--\n')
    return b'\n'.join(l for l in head.split(b'\n') if not re.match(rb'^[MADT]\t', l)) + sep + state



def case(scen, *args, input=None, stderr=False, norm=None, mutates=False):
    CASES.append((scen, list(args), input, stderr, norm, mutates))


# ---- status (lib/git/status.ts)
for s in ('empty', 'clean', 'dirty', 'upstream', 'conflict'):
    case(s, 'status', '--untracked-files=all', '--branch', '--porcelain=2', '-z')
    case(s, 'status', '--branch', '--porcelain=2', '-z')
case('dirty', 'status', '--porcelain=2', '-z', '--untracked-files=all', '--', 'src')

# ---- log (lib/git/log.ts)
LOGFMT = '--format=%H%x00%h%x00%s%x00%b%x00%an <%ae> %ad%x00%cn <%ce> %cd%x00%P%x00%(trailers:unfold,only)%x00%D'
for s in ('clean', 'upstream', 'conflict'):
    case(s, 'log', '--date=raw', '--max-count=100', '-z', LOGFMT, '--no-show-signature', '--no-color', '--')
case('upstream', 'log', '--date=raw', '-z', LOGFMT, '--no-show-signature', '--no-color', '--not', '--remotes', '--not', '--end-of-options', 'HEAD', '--')
case('upstream', 'log', '--date=raw', '--max-count=1', '--skip=1', '-z', LOGFMT, '--no-show-signature', '--no-color', '--end-of-options', 'main~1..main', '--')
case('empty', 'log', '--date=raw', '-z', LOGFMT, '--')
for rev in ('HEAD', 'HEAD~1'):
    case('clean', 'log', rev, '-C', '-M', '-m', '-1', '--no-show-signature', '--first-parent', '--raw', '--format=format:', '--numstat', '-z', '--')
    case('clean', 'log', rev, '-m', '-1', '--first-parent', '--patch-with-raw', '--format=', '-z', '--no-color', '--', ':(literal)src/main.c')
case('conflict', 'log', 'HEAD~1', '-C', '-M', '-m', '-1', '--no-show-signature', '--first-parent', '--raw', '--format=format:', '--numstat', '-z', '--')
case('clean', 'log', '--format=format:%an <%ae> %ad', '--no-walk=unsorted', '--date=raw', '-z', '--stdin', input=b'HEAD\nfeature')
case('clean', 'log', '-g', '--no-abbrev-commit', '--pretty=oneline', 'HEAD', '-n', '2500', '--')
case('upstream', 'log', '-g', '-z', '--format=%gD%x00%H%x00%gs%x00%T%x00%P', 'refs/stash', '--')
case('clean', 'log', '--oneline', '--decorate')
case('clean', 'log')
# ---- rev-list
case('upstream', 'rev-list', '--left-right', '--count', '--end-of-options', 'main...origin/main', '--')
case('upstream', 'rev-list', '--reverse', '--oneline', '--no-abbrev-commit', '--end-of-options', 'origin/main..main', '--')
case('conflict', 'rev-list', '-1', '--merges', '--end-of-options', 'HEAD~2..HEAD', '--')
case('clean', 'rev-list', '--left-right', '--count', '--end-of-options', 'main...nonexist', '--')
# ---- diff (lib/git/diff.ts)
for p in ('README.md', 'src/util.c', 'bin.dat'):
    case('dirty', 'diff', '--no-ext-diff', '--patch-with-raw', '-z', '--no-color', 'HEAD', '--', ':(literal)' + p)
case('dirty', 'diff', '--no-ext-diff', '--patch-with-raw', '-z', '--no-color', '--', ':(literal)renamed ü.txt')
case('dirty', 'diff', '--no-ext-diff', '--patch-with-raw', '-z', '--no-color', '--no-index', '--', '/dev/null', 'top.txt')
case('dirty', 'diff', '-w', '--no-ext-diff', '--patch-with-raw', '-z', '--no-color', 'HEAD', '--', ':(literal)README.md')
case('clean', 'diff', 'HEAD~1', 'HEAD', '-C', '-M', '-z', '--raw', '--numstat', '--')
case('clean', 'diff', '--merge-base', '-C', '-M', '-z', '--raw', '--numstat', '--end-of-options', 'feature', 'main', '--')
case('clean', 'diff', 'nonexist^', 'HEAD', '-C', '-M', '-z', '--raw', '--numstat', '--')
case('conflict', 'diff', '--check')
case('conflict', 'diff', '--numstat', '-z', 'MERGE_HEAD')
case('dirty', 'diff-index', '--cached', '--name-status', '--no-renames', '-z', 'HEAD', '--')
case('empty', 'diff-index', '--cached', '--name-status', '--no-renames', '-z', 'HEAD', '--')
# ---- show
case('clean', 'show', 'HEAD:src/main.c')
case('clean', 'show', 'HEAD~1:bin.dat')
case('dirty', 'show', 'HEAD:top.txt')
case('conflict', 'show', ':2:README.md')
case('conflict', 'show', ':3:README.md')

# ---- refs, config, repository (sections 8.2, 8.3, 8.13-8.31 of the call specification)
FER = '--format=%00%(refname)%00%(refname:short)%00%(upstream:short)%00%(objectname)%00%(symref)%00'
case('upstream', 'for-each-ref', FER, 'refs/heads', 'refs/remotes')
case('upstream', 'for-each-ref', '--format=%00%(refname)%00%(objectname)%00%(upstream)%00%(symref)%00%(HEAD)%00', 'refs/heads', 'refs/remotes')
case('empty', 'for-each-ref', FER)
case('clean', 'rev-parse', '--is-bare-repository', '--show-cdup', '--git-dir')
case('clean', 'rev-parse', '--git-dir')
case('clean', 'rev-parse', '--verify', '--quiet', '--end-of-options', 'main^{commit}')
case('clean', 'rev-parse', '--verify', '--quiet', '--end-of-options', 'nonexist^{commit}')
case('clean', 'rev-parse', '--path-format=absolute', '--git-path', 'HEAD')
case('clean', 'rev-parse', '--git-path', 'hooks')
case('clean', 'rev-parse', '--absolute-git-dir')
case('upstream', 'rev-parse', '--symbolic-full-name', 'main@{upstream}')
case('clean', 'branch', '--format=%00%(refname:short)%00')
case('clean', 'branch', '--points-at=HEAD', '--format=%(refname:short)')
case('clean', 'branch', '--format=%00%(objectname)%00%(refname)%00', '--merged', 'main')
case('clean', 'merge-base', '--', 'main', 'feature')
case('upstream', 'symbolic-ref', '-q', 'refs/remotes/origin/HEAD')
case('clean', 'symbolic-ref', '-q', 'HEAD')
case('clean', 'show-ref', '--tags', '-d')
case('empty', 'show-ref', '--tags', '-d')
case('clean', 'var', 'GIT_AUTHOR_IDENT')
case('clean', 'config', '-z', 'core.autocrlf')
case('clean', 'config', '-z', '--type', 'bool', 'core.bare')
case('clean', 'config', '-z', 'pull.ff')
case('upstream', 'config', '--null', '--get-regexp', '^remote\\..+\\.url$')
case('upstream', '-c', 'transfer.credentialsInUrl=allow', 'ls-remote', '--get-url', '--', 'origin')
case('clean', 'config', '-z', '--local', 'user.name')
case('clean', 'ls-tree', 'HEAD', '--', 'src/main.c')
case('clean', 'check-attr', 'filter', 'README.md')
case('conflict', 'check-attr', '--stdin', '-z', 'merge', input=b'README.md')
case('clean', 'interpret-trailers', '--parse', input=b'Subject\n\nBody\n\nCo-authored-by: A <a@x>\nSigned-off-by: B <b@x>\n')
case('clean', 'interpret-trailers', '--no-divider', '--trailer', 'Co-authored-by=Name <n@example.com>', input=b'Summary\n\nDescription\n')
case('clean', 'interpret-trailers', '--no-divider', '--trailer', 'Co-authored-by=Name <n@example.com>', input=b'Summary\n')
case('clean', 'worktree', 'list', '--porcelain', '-z')
case('clean', 'submodule', 'status', '--')
case('clean', 'merge-tree', '--write-tree', '--name-only', '--no-messages', '-z', 'main', 'feature')
case('conflict', 'merge-tree', '--write-tree', '--name-only', '--no-messages', '-z', 'HEAD', 'feature', norm=lambda o: o[40:])

# ---- mutating commands: both sides on their own copy; the resulting state is compared too
M = dict(mutates=True)
case('dirty', 'reset', '--', '.', **M)
case('empty', 'reset', '--', '.', **M)
case('dirty', 'update-index', '--add', '--remove', '--replace', '-z', '--stdin', input=b'README.md\0top.txt\0bin.dat', **M)
case('dirty', 'update-index', '--add', '--remove', '--force-remove', '--replace', '-z', '--stdin', input=b'src/main.c', **M)
case('dirty', 'checkout-index', '-f', '-u', '-q', '--stdin', '-z', input=b'README.md\0src/util.c', **M)
case('dirty', 'commit', '-F', '-', input=b'Commit from stdin\n\nBody text\n', norm=first_line, **M)
case('clean', 'commit', '-F', '-', input=b'Nothing\n', **M)
case('clean', 'commit', '--allow-empty', '-F', '-', input=b'Empty\n', **M)
case('clean', 'commit', '--amend', '-F', '-', input=b'Amended message\n', norm=first_line, **M)
case('clean', 'branch', '--', 'newbranch', 'HEAD~1', **M)
case('clean', 'branch', '--', 'feature', **M)
case('clean', 'branch', '-m', 'feature', 'feature2', **M)
case('clean', 'branch', '-D', 'feature', **M)
case('clean', 'checkout', '--progress', 'feature', '--', **M)
case('dirty', 'checkout', 'feature', '--', norm=no_status_lines, **M)
case('upstream', 'checkout', '-b', 'tracking', 'refs/remotes/origin/feature', '--', norm=no_status_lines, **M)
case('clean', 'checkout', 'HEAD~1', **M)
case('dirty', '--literal-pathspecs', 'checkout', 'HEAD', '--', 'README.md', **M)
case('conflict', '--literal-pathspecs', 'checkout', '--theirs', '--', 'README.md', **M)
case('conflict', '--literal-pathspecs', 'add', '--', 'README.md', **M)
case('conflict', '--literal-pathspecs', 'rm', '--', 'README.md', **M)
case('dirty', 'rm', '--cached', '-r', '-f', '.', **M)
case('clean', 'reset', '--hard', 'HEAD~1', **M)
case('clean', 'reset', '--soft', 'HEAD~1', **M)
case('clean', 'tag', '-a', '-m', '', 'v2', 'HEAD', **M)
case('clean', 'tag', '-d', 'v1.0', **M)
case('clean', 'tag', '-a', '-m', '', 'v1.0', 'HEAD', **M)
case('clean', 'update-ref', 'refs/heads/x', 'HEAD~1', '-m', 'reason', **M)
case('clean', 'update-ref', '-d', 'refs/heads/feature', **M)
case('clean', 'config', '--replace-all', 'user.name', 'Someone', **M)
case('clean', 'config', '--unset-all', 'user.name', **M)
case('clean', 'remote', 'add', '--', 'upstream', 'https://example.com/x.git', **M)
case('upstream', 'remote', 'add', '--', 'origin', 'https://example.com/x.git', stderr=True, **M)
case('upstream', 'remote', 'remove', '--', 'origin', **M)
case('upstream', 'remote', 'set-url', '--', 'origin', 'https://example.com/y.git', **M)
case('upstream', 'remote', 'get-url', '--', 'origin')
case('clean', 'merge', '--', 'feature', norm=first_line, **M)
case('upstream', 'merge', '--', 'origin/main', norm=first_line, **M)
case('pick', 'cherry-pick', 'feature', norm=first_line, **M)
case('pick', 'merge', '--', 'feature', norm=first_line, **M)
case('pick', 'merge', '--squash', '--', 'feature', **M)
case('pick', 'rebase', '--', 'feature', 'main', stderr=False, **M)
case('pick', 'merge-tree', '--write-tree', '--name-only', '--no-messages', '-z', 'main', 'feature')
case('pick', 'rev-list', '--left-right', '--count', '--end-of-options', 'main...feature', '--')
case('clean', 'revert', 'HEAD', norm=first_line, **M)
case('upstream', 'stash', 'push', '-m', '!!GitHub_Desktop<main>', **M)
case('clean', 'stash', 'push', '-m', '!!GitHub_Desktop<main>', **M)
case('upstream', 'stash', 'show', 'refs/stash', '--raw', '--numstat', '-z', '--format=format:', '--no-show-signature', '--')
case('upstream', 'push', '--progress', '--', 'origin', 'main', **M)
case('upstream', 'fetch', '--prune', '--', 'origin', **M)
case('upstream', 'fetch', '.', '--show-forced-updates', '--no-write-fetch-head', '--stdin', input=b'refs/heads/main:refs/heads/feature', **M)


def main():
    fails = 0
    n = 0
    for scen, args, input, use_err, norm, mutates in CASES:
        label = f'{scen}: git {" ".join(args)}'
        if FILTER and FILTER not in label:
            continue
        n += 1
        if mutates:
            # run each side on its own copy
            src = scenario(scen)
            a, b = src + '.A', src + '.B'
            for x in (a, b):
                shutil.rmtree(x, ignore_errors=True)
                shutil.copytree(src, x, symlinks=True)
            ra = run(['git'], a, args, input)
            rb = run([GP, '--git', b], b, args, input)
        else:
            d = scenario(scen)
            ra = run(['git'], d, args, input)
            rb = run([GP, '--git', d], d, args, input)
        oa, ob = ra[1], rb[1]
        if mutates:
            def state(d):
                out = b''
                for cmd in (['status', '--porcelain=2', '--branch', '-z', '--untracked-files=all'],
                            ['for-each-ref', '--format=%(refname) %(objectname) %(symref) %(upstream)'],
                            ['ls-files', '-s'], ['stash', 'list'], ['config', '--local', '--list']):
                    p = subprocess.run(['git'] + cmd, cwd=d, env=ENV, capture_output=True)
                    out += p.stdout + b'|'
                for f in ('MERGE_HEAD', 'CHERRY_PICK_HEAD', 'REVERT_HEAD'):
                    out += (f + str(os.path.exists(os.path.join(d, '.git', f)))).encode()
                return out
            sa, sb = state(a), state(b)
            # stash commits differ in libgit2's way of building them; the entries are compared
            sa = re.sub(rb'refs/stash [0-9a-f]+', b'refs/stash X', sa)
            sb = re.sub(rb'refs/stash [0-9a-f]+', b'refs/stash X', sb)
            if sa != sb:
                oa += b'\n--state--\n' + sa
                ob += b'\n--state--\n' + sb
        if use_err:
            oa, ob = oa + b'\n--stderr--\n' + ra[2], ob + b'\n--stderr--\n' + rb[2]
        if norm:
            oa, ob = norm(oa), norm(ob)
        if ra[0] != rb[0] or oa != ob:
            fails += 1
            print(f'FAIL {label}\n  exit git={ra[0]} gitpaw={rb[0]}')
            print('  git:    ', oa[:1500])
            print('  gitpaw: ', ob[:1500])
            if rb[2]:
                print('  gitpaw stderr:', rb[2][:500])
        else:
            print(f'ok   {label}')
    print(f'{n - fails}/{n} passed ({ROOT})')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
