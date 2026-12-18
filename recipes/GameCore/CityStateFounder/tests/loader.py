"""Run in a fresh 64-bit Python process against the compiled GameCore DLL.
The image is synthetic. No engine functions are executed.
"""
import ctypes as c
import sys
from pathlib import Path

dll = c.CDLL(str(Path(sys.argv[1]).resolve()))
P, I, S, U = c.c_void_p, c.c_int, c.c_char_p, c.c_size_t
Query = c.CFUNCTYPE(P, S)
errors = []
sys.unraisablehook = errors.append


class Context(c.Structure):
	_fields_ = [('size', I), ('version', I), ('query', Query)]


class Image(c.Structure):
	_fields_ = [('size', I), ('image', I), ('base', U), ('length', U)]


memory = c.create_string_buffer(4096)
base = c.addressof(memory)
registrations, methods, names, refs = [], {}, [], []


def info(image, result):
	result.contents.base = base
	result.contents.length = len(memory)
	return True


def pattern(image, text, section, index):
	if mode == 'no_data' or (index > 1 and mode != 'duplicate'):
		return None
	return base


def symbol(image, name):
	names.append(name)
	if mode == 'conflict':
		return base + 1
	return None


def resolve(image, rva):
	refs.append(rva)
	if mode == 'missing':
		return None
	return base + len(refs) * 8


def bind(vm, index, key, address, internal):
	methods[key] = address


noop = c.CFUNCTYPE(None)(lambda: None)
functions = {
	'Log': c.CFUNCTYPE(None, S)(lambda text: None),
	'GetImageInfo': c.CFUNCTYPE(c.c_bool, I, c.POINTER(Image))(info),
	'GetSymbolDbState': c.CFUNCTYPE(I, I)(lambda _: state),
	'ResolveByPattern': c.CFUNCTYPE(P, I, S, I, I)(pattern),
	'ResolveByName': c.CFUNCTYPE(P, I, S)(symbol),
	'ResolveByRva': c.CFUNCTYPE(P, I, U)(resolve),
	'RegisterGameCoreScriptForGamePlay': c.CFUNCTYPE(None, P)(registrations.append),
	'LuaType': c.CFUNCTYPE(I, P, I)(lambda *_: 0),
	'LuaPushCFunctionField': c.CFUNCTYPE(None, P, I, S, P, S)(bind),
}
for key in ('GetPlayer MakeHash LuaCheckLString LuaGetTop LuaPushInteger '
			'LuaToNumber LuaSetField LuaCreateTable LuaNewGlobalTable LuaGetField LuaPop').split():
	functions[key] = noop
ctx = Context(c.sizeof(Context), 1, Query(lambda key: c.cast(functions.get(key.decode()), P).value))
dll.Civ6PluginKind.restype = c.c_uint64
assert dll.Civ6PluginKind() == (1 << 32) + 2
assert dll.OnLoad(None) == 0
for mode, state in [('no_db', 0), ('waiting', 1), ('failed', 2), ('missing', 4),
					('conflict', 4), ('no_data', 3), ('duplicate', 4)]:
	assert dll.OnLoad(c.byref(ctx)) == 0 and not registrations, mode
for state in [3, 4]:
	mode = 'mapped'
	names.clear()
	refs.clear()
	assert dll.OnLoad(c.byref(ctx)) == 1
	assert len(set(names)) == 27 and len(set(refs)) == 29
	assert len(registrations) == 1
	c.CFUNCTYPE(None, P)(registrations.pop())(1)
	assert len(methods) == 13
	for fn in methods.values():
		assert c.CFUNCTYPE(I, P)(fn)(1) == 0
	methods.clear()
	dll.OnUnload()
assert not errors, errors
print('Loader fixture passed')
