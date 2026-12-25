"""Load of the graphics card on Windows, process by process. Any vendor, no dependency, nothing drawn."""
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import re
import time

# Copies and video do not slow an editor down.
QUIET = ('copy', 'video', 'security', 'jpeg', 'vr')


class _Value(c.Structure):
    _fields_ = [('status', w.DWORD), ('number', c.c_double)]


class _Item(c.Structure):
    _fields_ = [('name', w.LPWSTR), ('value', _Value)]


class _Guid(c.Structure):
    _fields_ = [('a', w.DWORD), ('b', w.WORD), ('c', w.WORD), ('d', c.c_ubyte*8)]


class _Adapter(c.Structure):
    _fields_ = [('name', w.WCHAR*128), ('ids', w.UINT*4), ('memory', c.c_size_t), ('system', c.c_size_t),
                ('shared', c.c_size_t), ('low', w.DWORD), ('high', w.LONG), ('flags', w.UINT)]


def main_adapter():
    """Name, identifier used by the counters and dedicated bytes of the card with the most memory."""
    factory = c.c_void_p()
    kind = _Guid(0x770aae78, 0xf26f, 0x4dba, (c.c_ubyte*8)(0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87))
    c.OleDLL('dxgi').CreateDXGIFactory1(c.byref(kind), c.byref(factory))

    def method(item, index, *types):
        table = c.cast(item, c.POINTER(c.POINTER(c.c_void_p))).contents
        call = c.WINFUNCTYPE(c.c_long, c.c_void_p, *types)(table[index])
        return lambda *args: call(item, *args)
    best = None
    index = 0
    while True:
        adapter = c.c_void_p()
        if method(factory, 12, w.UINT, c.POINTER(c.c_void_p))(index, c.byref(adapter)):
            break
        info = _Adapter()
        if method(adapter, 10, c.POINTER(_Adapter))(c.byref(info)) == 0 and not info.flags & 2 and (not best or info.memory > best[2]):
            best = info.name, f'luid_0x{info.high & 0xffffffff:08x}_0x{info.low:08x}', info.memory
        method(adapter, 2)()
        index += 1
    method(factory, 2)()
    if not best:
        raise RuntimeError('Aucune carte graphique trouvée')
    return best


def process_name(pid):
    kernel = c.WinDLL('kernel32')
    kernel.OpenProcess.restype = w.HANDLE
    handle = kernel.OpenProcess(0x1000, False, pid)
    if not handle:
        return f'processus {pid}'
    try:
        text, size = c.create_unicode_buffer(1024), w.DWORD(1024)
        done = kernel.QueryFullProcessImageNameW(w.HANDLE(handle), 0, text, c.byref(size))
        return Path(text.value).name if done else f'processus {pid}'
    finally:
        kernel.CloseHandle(w.HANDLE(handle))


class Card:
    """The counters shown by the Windows task manager."""
    def __init__(self):
        self.pdh = c.WinDLL('pdh')
        self.name, self.luid, self.memory = main_adapter()
        self.query = c.c_void_p()
        self._check(self.pdh.PdhOpenQueryW(None, 0, c.byref(self.query)))
        self.counters = []
        for path in (r'\GPU Engine(*)\Utilization Percentage', r'\GPU Adapter Memory(*)\Dedicated Usage'):
            counter = c.c_void_p()
            self._check(self.pdh.PdhAddEnglishCounterW(self.query, path, 0, c.byref(counter)))
            self.counters.append(counter)
        self._check(self.pdh.PdhCollectQueryData(self.query))

    @staticmethod
    def _check(code):
        if code & 0xffffffff:
            raise RuntimeError(f'Compteurs de la carte graphique indisponibles (0x{code & 0xffffffff:08x}). Lancez le lot sans --wait-gpu.')

    def _read(self, counter):
        size, count = w.DWORD(0), w.DWORD(0)
        self.pdh.PdhGetFormattedCounterArrayW(counter, 0x200, c.byref(size), c.byref(count), None)
        if not size.value:
            return []
        data = c.create_string_buffer(size.value)
        self._check(self.pdh.PdhGetFormattedCounterArrayW(counter, 0x200, c.byref(size), c.byref(count), data))
        items = c.cast(data, c.POINTER(_Item))
        return [(items[i].name.lower(), items[i].value.number) for i in range(count.value) if items[i].value.status in (0, 1)]

    def sample(self, ours=(), seconds=1.):
        """Load of the busiest engine without the processes in ours, who makes it, and free video memory in MiB."""
        time.sleep(seconds)
        self._check(self.pdh.PdhCollectQueryData(self.query))
        engines, owners = {}, {}
        for name, value in self._read(self.counters[0]):
            found = re.match(r'pid_(\d+)_(luid_\w+?_0x\w+?)_phys_\d+_eng_(\d+)_engtype_(.*)', name)
            if not found or found[2] != self.luid or found[4].startswith(QUIET) or int(found[1]) in ours:
                continue
            engines[found[3]] = engines.get(found[3], 0)+value
            owners.setdefault(found[3], []).append((value, int(found[1])))
        used = sum(value for name, value in self._read(self.counters[1]) if name.startswith(self.luid))
        top = max(engines, key=engines.get, default=None)
        by = [f'{process_name(pid)} {value:.0f} %' for value, pid in sorted(owners.get(top, []), reverse=True)[:3] if value >= 1]
        return dict(load=min(100., engines.get(top, 0.)), by=by, free=(self.memory-used)/2**20)


class Gate:
    """Lets a batch go on only while nobody else needs the card."""
    def __init__(self, below=25, memory=4096, calm=8, patience=None, card=None, clock=time.monotonic):
        if not 1 <= below <= 100 or memory < 0 or calm < 0 or (patience is not None and patience <= 0):
            raise ValueError('Seuils de la carte graphique hors limites')
        self.card = card or Card()
        self.below, self.memory, self.calm, self.patience, self.clock = below, memory, calm, patience, clock

    def look(self, ours=(), memory=True):
        """None when the card is free, otherwise why it is not."""
        state = self.card.sample(ours)
        if state['load'] >= self.below:
            return dict(state, reason='carte graphique occupée à {:.0f} %{}'.format(state['load'], ' : '+', '.join(state['by']) if state['by'] else ''))
        if memory and state['free'] < self.memory:
            return dict(state, reason=f"{state['free']:.0f} Mio de mémoire vidéo libres, {self.memory} demandés")
        return None

    def wait(self, tell, ours=(), memory=True):
        """Seconds spent. Returns at once when the first look finds the card free, otherwise after `calm` quiet seconds."""
        start = self.clock()
        busy = self.look(ours, memory)
        if not busy:
            return self.clock()-start
        told = quiet = None
        while True:
            now = self.clock()
            if busy:
                quiet = None
                if told is None or now-told >= 60:
                    told = now
                    tell(busy['reason'])
                if self.patience is not None and now-start >= self.patience:
                    raise TimeoutError(f"Attente de {self.patience:.0f} s dépassée : {busy['reason']}. Relancez avec --retry-failed.")
            elif quiet is None:
                quiet = now
            if quiet is not None and now-quiet >= self.calm:
                return now-start
            busy = self.look(ours, memory)


if __name__ == '__main__':
    card = Card()
    print(card.name, f'{card.memory/2**20:.0f} Mio')
    for _ in range(3):
        state = card.sample()
        print(f"{state['load']:.0f} %, {state['free']:.0f} Mio libres", ', '.join(state['by']))
