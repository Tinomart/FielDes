'''
What each top-level statement of a script made, kept by what it was made OF.

A statement is not run again when its text is the same and everything it reads is what it was: the names it reads (and what the functions it calls read), the keys of its var()s, the
files it reads or writes, and, for the calls that mesh the region of the view, the view settings.  Where the statement stands does not matter, and neither does what was run in between:
a line added, removed, moved, undone, or the same text run again keeps every statement whose inputs did not change.  What is kept is handed back as it was: the same objects, so that what
the viewport has drawn of them stays drawn.

A value is known by what made it: a name bound by a statement carries a token made from that statement's own key, so a change travels to exactly the statements that depend on it.

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
'''
import ast
import builtins
import collections
import hashlib
import os
import types
import uuid

__all__ = ['Run', 'forget']

_VERSION = 1
_entries = collections.OrderedDict()        # key -> what the statement made
_serial = 0                                 # the number of the run
_KEEP_RUNS = 12                             # an entry no run has used for this many runs is dropped (an edit undone later than that runs again)
_KEEP_ENTRIES = 20000
_MISSING = object()
_HOST_SETTINGS = ('__resolution', '__quality', '__bounds', '__auto_scale')

# a method call that changes what it is called on
_MUTATORS = frozenset(('append', 'extend', 'insert', 'pop', 'remove', 'clear', 'update', 'add', 'sort', 'reverse', 'setdefault', 'popitem', 'discard', 'fill', 'resize', 'put'))
# names whose values are not the same from one run to the next, whatever the text says
_NEVER_SAME = frozenset(('random', 'time', 'datetime', 'uuid', 'secrets', 'app', 'input'))
# calls whose result depends on a file: its time and size are part of what the statement reads
_FILE_CALLS = ('import_', 'load', 'read', 'open', 'export', 'save', 'write', 'paint_layer')
# calls that make something of the region of the view: the settings are part of what they read.  (An export reads the resolution and quality; the region only when auto_scale is off, or when the region cut the
# surface it wrote -- see the `region` of an entry: a region that follows the models grows and shrinks with them, and a part that lies inside it is the same file in any of them)
_VIEW_CALLS = ('plane', 'sphere_surface', 'cylinder_surface', 'wave_surface')
_VIEW_SETTERS = frozenset(('set_bounds', 'set_resolution', 'set_quality'))


def forget():
    ''' Everything kept is dropped: the next run runs every statement '''
    _entries.clear()


def _digest(*parts):
    return hashlib.sha1(repr(parts).encode('utf-8', 'surrogatepass')).hexdigest()


def _base_name(node):
    while isinstance(node, (ast.Attribute, ast.Subscript, ast.Starred)):
        node = node.value
    return node.id if isinstance(node, ast.Name) else None


def _walk_outside_definitions(node):
    ''' The nodes of a statement that run when it runs: the body of a function or a class it defines does not '''
    todo = [node]
    while todo:
        n = todo.pop()
        yield n
        if isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef, ast.Lambda)):
            todo.extend(getattr(n, 'decorator_list', []))
            todo.extend(d for d in n.args.defaults + n.args.kw_defaults if d is not None)
            continue
        todo.extend(ast.iter_child_nodes(n))


def _stores(p):
    names = set()
    for n in _walk_outside_definitions(p):
        if isinstance(n, ast.Name) and isinstance(n.ctx, (ast.Store, ast.Del)):
            names.add(n.id)
        elif isinstance(n, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            names.add(n.name)
        elif isinstance(n, (ast.Import, ast.ImportFrom)):
            names.update((a.asname or a.name).split('.')[0] for a in n.names if a.name != '*')
    return names


def _loads(node):
    names = set()
    for n in ast.walk(node):
        if isinstance(n, ast.Name) and isinstance(n.ctx, (ast.Load, ast.Del)):
            names.add(n.id)
        elif isinstance(n, ast.AugAssign):
            b = _base_name(n.target)
            if b:
                names.add(b)
    return names


def _mutated(nodes):
    ''' The names whose value the code changes where it is (a list appended to, an item or an attribute set) '''
    out = set()
    for n in nodes:
        target = None
        if isinstance(n, (ast.Subscript, ast.Attribute)) and isinstance(n.ctx, (ast.Store, ast.Del)):
            target = n
        elif isinstance(n, ast.AugAssign):
            target = n.target
        elif isinstance(n, ast.Call) and isinstance(n.func, ast.Attribute) and n.func.attr in _MUTATORS:
            target = n.func.value
        elif isinstance(n, ast.Expr) and isinstance(n.value, ast.Call) and isinstance(n.value.func, ast.Attribute):
            target = n.value.func.value                 # (a method called for what it does, not for what it gives)
        if target is not None:
            b = _base_name(target)
            if b:
                out.add(b)
    return out


def _called(node):
    names = set()
    for n in ast.walk(node):
        if isinstance(n, ast.Call):
            f = n.func
            if isinstance(f, ast.Name):
                names.add(f.id)
            elif isinstance(f, ast.Attribute):
                names.add(f.attr)
    return names


class _Definition:
    ''' What a function or a class of the script reads and changes that is not its own: a statement that calls it reads and changes that too '''

    def __init__(self, node):
        body = [n for stmt in node.body for n in ast.walk(stmt)]
        params = set()
        if hasattr(node, 'args'):
            a = node.args
            params = {x.arg for x in a.posonlyargs + a.args + a.kwonlyargs}
            params |= {x.arg for x in (a.vararg, a.kwarg) if x is not None}
        declared = {g for n in body if isinstance(n, ast.Global) for g in n.names}
        local = {n.id for n in body if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store)} - declared
        loads = set()
        for stmt in node.body:
            loads |= _loads(stmt)
        self.free = loads - params - local
        self.stores = declared & {n.id for n in body if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store)}
        self.changes = (_mutated(body) - local - params) | self.stores
        self.changes_arguments = bool(_mutated(body) & params)
        self.calls = _called(node)


def _is_container(v):
    return type(v) in (list, dict, set, bytearray) or type(v).__name__ == 'ndarray'


def _copy(v, depth=0):
    ''' A value as it is now: lists, dictionaries, sets and arrays are copied (a later statement changes them where they are), everything else is the very same object '''
    if depth > 8:
        return v
    t = type(v)
    if t is list:
        return [_copy(x, depth + 1) for x in v]
    if t is dict:
        return {k: _copy(x, depth + 1) for k, x in v.items()}
    if t is set:
        return set(v)
    if t is bytearray:
        return bytearray(v)
    if t is tuple:
        return tuple(_copy(x, depth + 1) for x in v)
    if t.__name__ == 'ndarray':
        return v.copy()
    return v


def _host():
    try:
        import _fieldes_host as host
        return host
    except ImportError:
        return None


def _settings():
    host = _host()
    return None if host is None else tuple(getattr(host, n, None) for n in _HOST_SETTINGS)


def _host_list(name):
    found = getattr(_host(), name, None)
    return found if isinstance(found, list) else []


def _requests():
    ''' (measured in a window: a script with a region smaller than its model, ending in export_scene, wrote no file): the files that the statements of this run have asked for (export_scene, export_model).  A statement that is
        kept is not run, so it did not ask again, and the run handed the viewport an empty list, which took the place of the request that the run before had made and the viewport had not written yet.  What a statement asked for is
        kept with it and asked again when it is kept '''
    try:
        from fieldes import final
        return final._REQUESTS
    except Exception:
        return []


def _imports_noted():
    try:
        from fieldes.stdlib import cad_import
        return cad_import._run_imports
    except Exception:
        return []


def _view_cuts():
    ''' How many surfaces an export has written that the region of the view cut off '''
    try:
        from fieldes.stdlib import exporting
        return exporting.view_cuts
    except Exception:
        return 0


def _stat(path):
    try:
        st = os.stat(path)
        return (st.st_mtime_ns, st.st_size)
    except (OSError, ValueError):
        return None


def _blocks_stamp():
    try:
        from fieldes import blocks
        found = []
        for folder in blocks._folders():
            if os.path.isdir(folder):
                found.extend((f, _stat(os.path.join(folder, f))) for f in sorted(os.listdir(folder)) if f.endswith('.py'))
        return _digest(found)
    except Exception:
        return ''


def _path_functions():
    import os
    import tempfile
    return {'os.path.join': os.path.join, 'os.path.abspath': os.path.abspath, 'os.path.normpath': os.path.normpath, 'os.path.expanduser': os.path.expanduser,
            'os.path.dirname': os.path.dirname, 'os.path.basename': os.path.basename, 'tempfile.gettempdir': tempfile.gettempdir}


def _dotted(node):
    ''' `os.path.join` for the function of a call written so, else '' '''
    parts = []
    while isinstance(node, ast.Attribute):
        parts.append(node.attr)
        node = node.value
    if isinstance(node, ast.Name):
        parts.append(node.id)
        return '.'.join(reversed(parts))
    return ''


def _path_value(node, gs):
    ''' The value of an expression that only BUILDS a file name -- strings, names that hold strings, `+` of them, os.path.join / abspath / normpath / expanduser / dirname / basename of them and tempfile.gettempdir() --,
        else None.  Nothing else is ever called: a statement is not run to find out which file it reads '''
    if isinstance(node, ast.Constant):
        return node.value if isinstance(node.value, str) else None
    if isinstance(node, ast.Name):
        value = gs.get(node.id)
        return value if isinstance(value, str) else None
    if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
        left, right = _path_value(node.left, gs), _path_value(node.right, gs)
        return left + right if left is not None and right is not None else None
    if isinstance(node, ast.Call) and not node.keywords:
        function = _path_functions().get(_dotted(node.func))
        if function is None:
            return None
        args = [_path_value(a, gs) for a in node.args]
        if any(a is None for a in args):
            return None
        try:
            return function(*args)
        except Exception:
            return None
    return None


class _Step:
    ''' One statement of a run: `entry` is what an earlier run made of it (replay it), else it is run and then kept '''

    def __init__(self):
        self.key = None
        self.entry = None
        self.writes = set()
        self.keep = False
        self.unique = False
        self.files = None


class Run:
    ''' The cache as one run of a script uses it '''

    def __init__(self, env, block_names):
        global _serial
        _serial += 1
        self.tokens = {}                    # name -> what made the value it holds
        self.definitions = {}               # name -> _Definition
        self.env_key = tuple(sorted((n, id(v)) for n, v in env.items() if n != 'var'))
        self.block_names = set(block_names)
        self.blocks = _blocks_stamp() if block_names else ''
        self.kept = 0

    # -- what a statement reads and writes --------------------------------------------------------------------------------
    def _closure(self, names):
        seen, todo = set(), list(names)
        while todo:
            n = todo.pop()
            if n in seen:
                continue
            seen.add(n)
            d = self.definitions.get(n)
            if d is not None:
                todo.extend(d.free)
        return seen

    def _token(self, name, gs):
        t = self.tokens.get(name)
        if t is not None:
            return t
        if name in self.block_names:
            return 'block:' + self.blocks
        if name in gs:
            return 'given'
        return 'builtin' if hasattr(builtins, name) else 'none'

    def _files(self, p, reads, gs):
        found = [n.value for n in ast.walk(p) if isinstance(n, ast.Constant) and isinstance(n.value, str)]
        found += [gs[n] for n in reads if isinstance(gs.get(n), str)]
        found += [v for v in (_path_value(n, gs) for n in ast.walk(p) if isinstance(n, (ast.Call, ast.BinOp))) if v]
        return tuple((s, _stat(s)) for s in found if 0 < len(s) < 1000 and '\n' not in s and ('/' in s or '\\' in s or '.' in s))

    def _key(self, p, source_lines, reads, gs, called):
        text = '\n'.join(source_lines[p.lineno - 1:p.end_lineno])
        var_keys = tuple(n.args[2].value for n in ast.walk(p)
                         if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id == 'var' and len(n.args) == 3)
        files = self._files(p, reads, gs) if any(c.startswith(_FILE_CALLS) for c in called) else ()
        view = ''
        if any(c.startswith(_VIEW_CALLS) for c in called):
            view = repr(_settings())
        elif any(c.startswith('export') for c in called):
            now = _settings()
            if now is not None:
                resolution, quality, bounds, auto = now
                view = repr((resolution, quality, bounds if auto is False else None, auto))
        return _digest(_VERSION, p.col_offset, text, self.env_key, tuple((n, self._token(n, gs)) for n in sorted(reads) if n != 'var'), var_keys, files, view)

    def step(self, p, source_lines, gs, state):
        ''' Looks the statement up.  Called before it runs '''
        s = _Step()
        s.before = {'names': set(gs), 'settings': _settings(), 'vars': len(state['var_calls']), 'gizmos': len(_host_list('__gizmo_vars')),
                    'imports': len(_imports_noted()), 'printed': len(state['printed'].getvalue()), 'cuts': _view_cuts()}
        s.before['requests'] = len(_requests())
        if isinstance(p, ast.Expr) and isinstance(p.value, (ast.Name, ast.Constant)):
            return s                        # (it only shows a model, or says something: nothing is made)
        reads = self._closure(_loads(p))
        called = _called(p)
        stored = _stores(p)
        writes = stored | _mutated(_walk_outside_definitions(p))
        for name in reads:
            d = self.definitions.get(name)
            if d is not None:
                writes |= d.changes
                stored |= d.stores
                called |= d.calls
                if d.changes_arguments:
                    writes |= {a.id for n in ast.walk(p) if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id == name
                               for a in n.args if isinstance(a, ast.Name)}
        # (a module that is only called into is not changed by it.  A name that the statement assigns is written whatever it held before: the library's own modules are
        # names of a script too -- fbx, text, points, profile -- and a script may use any of them for a model of its own)
        s.writes = {n for n in writes if n in stored or not isinstance(gs.get(n), types.ModuleType)}
        s.reads, s.called, s.source_lines = reads, called, source_lines
        try:
            s.key = self._key(p, source_lines, reads, gs, called)
        except Exception:
            s.unique = True
            return s
        s.unique = bool(reads & _NEVER_SAME) or 'input' in called
        # (the view settings are set again every run -- the application empties them when a run begins -- and cost nothing)
        s.keep = not s.unique and not isinstance(p, (ast.Import, ast.ImportFrom, ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)) and not called & _VIEW_SETTERS
        if s.keep:
            s.entry = _entries.get(s.key)
            if s.entry is not None and s.entry['region'] is not None and (s.before['settings'] is None or s.before['settings'][2] != s.entry['region']):
                s.entry = None                  # (the region of the view cut what it wrote, and the region is another now)
        return s

    # -- after the statement, or in its place ----------------------------------------------------------------------------
    def _name_writes(self, s):
        for n in s.writes:
            self.tokens[n] = uuid.uuid4().hex if (s.unique or s.key is None) else _digest(s.key, n)

    def replay(self, s, p, gs, state):
        ''' Puts back what the statement made: returns its result '''
        e = s.entry
        e['run'] = _serial
        _entries.move_to_end(s.key)
        for name, value in e['bind'].items():
            if value is _MISSING:
                gs.pop(name, None)
            else:
                gs[name] = _copy(value)
        for value, where, key in e['vars']:
            gs['var'](value, (where[0] + p.lineno, where[1] + p.lineno, where[2], where[3]), key)      # (the same variable, by its key)
        _host_list('__gizmo_vars').extend(e['gizmos'])
        host = _host()
        if host is not None:
            for name, value in e['settings']:
                setattr(host, name, value)
        _imports_noted().extend(e['imports'])
        _requests().extend(e.get('requests', []))
        if e['printed']:
            state['printed'].write(e['printed'])
        self._name_writes(s)
        self.kept += 1
        return _copy(e['result'])

    def ran(self, s, p, gs, state, result):
        ''' The statement has run: what it made is kept '''
        if isinstance(p, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            self.definitions[p.name] = _Definition(p)
        if isinstance(p, ast.Assign) and isinstance(p.value, ast.Lambda):
            node = ast.FunctionDef(name='_', args=p.value.args, body=[ast.Expr(value=p.value.body)], decorator_list=[])
            for t in p.targets:
                if isinstance(t, ast.Name):
                    self.definitions[t.id] = _Definition(node)
        if s.key is None and not s.unique:
            return
        if isinstance(p, (ast.Import, ast.ImportFrom)):
            self._imported(s, p, gs)
            return
        # (two names for one list: changing one changes the other, which a copy would not do -- such a statement is run every time)
        shared = set()
        for n in s.writes:
            v = gs.get(n)
            if _is_container(v):
                others = {m for m in self.tokens if m != n and gs.get(m) is v}
                if others:
                    shared |= others | {n}
        changed_in_place = {n for n in _mutated(_walk_outside_definitions(p)) & s.writes
                            if n in gs and not _is_container(gs[n]) and n in self.tokens and not _is_plain(gs[n])}
        if shared or changed_in_place:
            s.keep, s.unique = False, True
            s.writes |= shared
        if s.keep and any(c.startswith(_FILE_CALLS) for c in s.called):
            # (a statement that wrote the file it names is known by the file as it is NOW, which is how the next run finds it; computed before its names get their tokens)
            s.key = self._key(p, s.source_lines, s.reads, gs, s.called)
        self._name_writes(s)
        if not s.keep:
            return
        now = _settings()
        entry = {
            'run': _serial,
            'bind': {n: (_copy(gs[n]) if n in gs else _MISSING) for n in s.writes},
            'result': _copy(result),
            'vars': [(call[0], (call[1][0] - p.lineno, call[1][1] - p.lineno, call[1][2], call[1][3]), call[2])
                     for call in state['var_calls'][s.before['vars']:] if len(call) >= 3],
            'gizmos': _host_list('__gizmo_vars')[s.before['gizmos']:],
            'settings': [] if now is None else [(name, value) for name, value, was in zip(_HOST_SETTINGS, now, s.before['settings']) if value != was],
            'printed': state['printed'].getvalue()[s.before['printed']:],
            'imports': list(_imports_noted()[s.before['imports']:]),
            'region': now[2] if now is not None and _view_cuts() != s.before['cuts'] else None,
        }
        entry['requests'] = list(_requests()[s.before['requests']:])
        _entries[s.key] = entry

    def _imported(self, s, p, gs):
        ''' An import is cheap and runs every time; what it binds is the same while the module's file is '''
        names = {n for n in s.writes}
        if isinstance(p, ast.ImportFrom) and any(a.name == '*' for a in p.names):
            names |= set(gs) - s.before['names']
        for n in names:
            v = gs.get(n)
            module = v if isinstance(v, types.ModuleType) else __import__('sys').modules.get(getattr(v, '__module__', None) or '')
            path = getattr(module, '__file__', None)
            self.tokens[n] = _digest(s.key, n, _stat(path) if path else None)

    def finished(self):
        ''' The end of a run: what no run has used for a while is dropped '''
        old = [k for k, e in _entries.items() if e['run'] < _serial - _KEEP_RUNS]
        for k in old:
            del _entries[k]
        while len(_entries) > _KEEP_ENTRIES:
            _entries.popitem(last=False)


def _is_plain(v):
    ''' A value that a statement cannot change where it is: a number, a text, a tuple '''
    return v is None or isinstance(v, (bool, int, float, complex, str, bytes, tuple, frozenset))
