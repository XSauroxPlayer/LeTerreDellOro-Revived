"""Fixes bugs in the game's own Lua scripts (Data/guilds/*.cs). Run on a game folder; already fixed files are
left alone, unknown ones are refused.

Guild final quest, stage 1 of <g>_plot02_dlg.cs (trade, warrior and mage guilds): the script calls
SetDialogTargetPerson(TG_Giver), but TG_Giver is a Lua global nobody sets (the guild master is only a story-node
alias), so the dialog names nobody: "#TargetName da #TargetTown mi disse..." loses the name and the town. The
fix does what <g>_plot07_dlg.cs does: SetDialogTargetPerson(GetNodePersonID('TG_PLOT', 'TG_Giver')).

Usage: python tools/fix_scripts.py <game folder>
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from luapatch import Script, ab  # noqa: E402

GUILDS = ('tg', 'dwg', 'dmg', 'wmg', 'wwg')


def fix_guild_plot02(path, guild):
    node, alias = f'{guild.upper()}_PLOT', f'{guild.upper()}_Giver'
    sc = Script(path)
    fixed = [('GETGLOBAL', 'SetDialogTargetPerson'), ('GETGLOBAL', 'GetNodePersonID'), ('PUSHSTRING', node),
             ('PUSHSTRING', alias), ('CALL', (1, 1)), ('CALL', (0, 0))]
    if sc.listing(3, 9) == fixed:
        return 'already fixed'
    g, p = sc.getglobal, sc.pushstring
    sc.replace(3, 6, [g('SetDialogTargetPerson'), g('GetNodePersonID'), p(node), p(alias), ab('CALL', 1, 1),
                      ab('CALL', 0, 0)], stack=4,
               expect=[('GETGLOBAL', 'SetDialogTargetPerson'), ('GETGLOBAL', alias), ('CALL', (0, 0))])
    sc.save()
    return 'fixed'


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    guilds = Path(sys.argv[1]) / 'Data' / 'guilds'
    for guild in GUILDS:
        path = guilds / f'{guild}_plot02_dlg.cs'
        print(f'{path.name}: {fix_guild_plot02(path, guild)}')


if __name__ == '__main__':
    main()
