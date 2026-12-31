'''
`alpha=` for the functions that make something that is drawn and take no placement arguments (see fieldes.stdlib.placement) -- a body made of points (morph_polyhedron, morph_body), an
armature, a feature model, a line, a spline, a profile, a terrain.  They are placed by their points, so they have no `position=`, `rotation=` and `scale=` of their own, but how solid they
are drawn is one number like every model's: `alpha=1` is written in the call when the entry of the menu makes it, shows in the model tree as a row of its own and is edited there.

`install(namespace)` runs once the library is made (stdlib/__init__.py) and gives each of these functions the keyword-only argument `alpha`; a call that gives none is the function as it was.
'''
import functools
import inspect

KINDS = ('morph_polyhedron', 'morph_body', 'armature', 'feature_model', 'polyline', 'spline', 'profile', 'terrain', 'chain', 'low_level_body')


def _solid(alpha):
    ''' The alpha as a number from 0 to 1 (a var() is read at its value in this run) '''
    from fieldes.stdlib.placement import _alpha_value
    return _alpha_value(alpha)


def _wrap(function, signature):
    @functools.wraps(function)
    def with_alpha(*args, alpha=None, **kwargs):
        out = function(*args, **kwargs)
        if alpha is not None:
            value = _solid(alpha)
            if value is not None:
                try:
                    out._alpha = value
                except AttributeError:
                    raise TypeError('alpha=: a %s has no surface to draw see-through' % type(out).__name__) from None
        return out

    parameters = list(signature.parameters.values())
    extra = inspect.Parameter('alpha', inspect.Parameter.KEYWORD_ONLY, default=None)
    if parameters and parameters[-1].kind == inspect.Parameter.VAR_KEYWORD:
        parameters = parameters[:-1] + [extra] + parameters[-1:]
    else:
        parameters = parameters + [extra]
    with_alpha.__signature__ = signature.replace(parameters=parameters)
    with_alpha._takes_alpha = True
    return with_alpha


def install(namespace):
    ''' Gives the functions of KINDS the argument `alpha` in `namespace` (what `from fieldes import *` brings in) '''
    for name in KINDS:
        function = namespace.get(name)
        if function is None or getattr(function, '_placeable', False) or getattr(function, '_takes_alpha', False):
            continue
        try:
            signature = inspect.signature(function)
        except (TypeError, ValueError):
            continue
        if 'alpha' in signature.parameters:
            function._takes_alpha = True
            continue
        namespace[name] = _wrap(function, signature)
