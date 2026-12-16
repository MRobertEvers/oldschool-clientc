# qcc_all.py: every check_* of tools/check_quest_combat_contract.py, each failure listed (require() prints).
import sys
sys.path.insert(0, 'tools')
src = open('tools/check_quest_combat_contract.py').read()
src = src.replace('def require(condition: bool, message: str) -> None:\n    if not condition:\n        raise ValueError(message)',
                  'def require(condition: bool, message: str) -> None:\n    if not condition:\n        print("FINDING:", message)')
g = {'__name__': 'qcc', '__file__': '/home/mrobe/mi-pk9/tools/check_quest_combat_contract.py'}
exec(compile(src, 'qcc', 'exec'), g)
for name in [n for n in g if n.startswith('check_')]:
    try:
        g[name]()
    except Exception as e:
        print('ABORT', name, type(e).__name__, str(e)[:200])
