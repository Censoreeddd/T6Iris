"""Per-import diagnostics, timings and portable process-memory observations."""
import contextlib
import json
import time
from collections import Counter


def summarize_events(events):
    """Keep every diagnostic, while reporting severity separately to the user."""
    severity = Counter(event.get('severity', 'WARNING') for event in events)
    groups = Counter((event.get('severity', 'WARNING'), event['category'],
                      event.get('setting', ''), event['message']) for event in events)
    return {'errors': severity['ERROR'], 'warnings': severity['WARNING'],
            'notes': severity['INFO'], 'unique_groups': len(groups),
            'affected_materials': len({e['material'] for e in events if e.get('material')})}


def import_message(report, report_name):
    counts = summarize_events(report['events'])
    location = 'Details: Text Editor > ' + report_name
    if counts['errors']:
        return {'WARNING'}, 'Map imported with %d material/data errors; %d warnings, %d notes. %s' % (counts['errors'], counts['warnings'], counts['notes'], location)
    if counts['warnings']:
        return {'WARNING'}, 'Map imported: no errors; %d conversion warnings, %d notes. %s' % (counts['warnings'], counts['notes'], location)
    return {'INFO'}, 'Map imported: no errors; %d notes. %s' % (counts['notes'], location)


def memory_snapshot():
    try:
        import ctypes
        from ctypes import wintypes
        class Counters(ctypes.Structure):
            _fields_ = [('cb', wintypes.DWORD), ('PageFaultCount', wintypes.DWORD)] + [
                (name, ctypes.c_size_t) for name in ('PeakWorkingSetSize', 'WorkingSetSize',
                'QuotaPeakPagedPoolUsage', 'QuotaPagedPoolUsage', 'QuotaPeakNonPagedPoolUsage',
                'QuotaNonPagedPoolUsage', 'PagefileUsage', 'PeakPagefileUsage')]
        counters = Counters(); counters.cb = ctypes.sizeof(counters)
        kernel = ctypes.WinDLL('kernel32'); kernel.GetCurrentProcess.restype = wintypes.HANDLE
        psapi = ctypes.WinDLL('psapi')
        psapi.GetProcessMemoryInfo.argtypes = (wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD)
        if psapi.GetProcessMemoryInfo(kernel.GetCurrentProcess(), ctypes.byref(counters), counters.cb):
            return {'working_set_bytes': counters.WorkingSetSize,
                    'process_peak_working_set_bytes': counters.PeakWorkingSetSize}
    except (ImportError, AttributeError, OSError):
        pass
    return {'working_set_bytes': None, 'process_peak_working_set_bytes': None}


class ImportDiagnostics:
    def __init__(self, source):
        self.source = source
        self.events = []
        self.timings = {}
        self.counts = {}
        self.started = time.perf_counter()
        self.memory_before = memory_snapshot()

    def record(self, category, message, **context):
        self.events.append(dict(category=category, message=message, **context))

    @contextlib.contextmanager
    def measure(self, stage):
        start = time.perf_counter()
        try:
            yield
        finally:
            self.timings[stage] = self.timings.get(stage, 0.0) + time.perf_counter() - start

    def report(self):
        return {'source': self.source,
                'status': 'FAILED' if any(e['category']=='fatal_import_error' for e in self.events) else 'PARTIAL' if any(e.get('severity', 'WARNING') == 'ERROR' for e in self.events) else 'COMPLETE_WITH_NOTES' if self.events else 'COMPLETE',
                'counts': self.counts,
                'elapsed_seconds': time.perf_counter() - self.started,
                'timings_seconds': self.timings,
                'memory_before': self.memory_before, 'memory_after': memory_snapshot(),
                'event_counts': dict(Counter(e['category'] for e in self.events)),
                'summary': summarize_events(self.events),
                'events': self.events}

    def publish(self, scene):
        import bpy
        text = bpy.data.texts.new('C2M Import Report')
        text.write(json.dumps(self.report(), indent=2, default=str))
        scene['c2m_last_report'] = text.name
        return text.name
