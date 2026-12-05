"""Start the configured native Octane server when this workflow needs it.

No process is ever stopped. No preferences, scene data, or Windows startup items
are changed. Background registration is inert; explicit imports can still wait
for their configured server before creating Octane nodes.
"""
from pathlib import Path
import socket,subprocess,os,time,csv,io

_process=None
_deadline=0.0
_registered=False
_last_error=''
STARTUP_TIMEOUT_SECONDS=45.0

def _reachable(host,port):
    try:
        with socket.create_connection((host,port),timeout=.15):return True
    except OSError:return False

def _resolve_executable(configured):
    if not configured:raise RuntimeError('Choose the matching Octane server folder in the native Octane add-on preferences first.')
    p=Path(os.path.expandvars(os.path.expanduser(configured))).resolve()
    if p.is_dir():p=p/'OctaneServer.exe'
    if p.name.lower()!='octaneserver.exe' or not p.is_file():
        raise RuntimeError('The configured Octane server folder must contain OctaneServer.exe: '+str(p))
    return p

def _server_process_exists():
    if os.name!='nt':return False
    flags=getattr(subprocess,'CREATE_NO_WINDOW',0)
    result=subprocess.run(['tasklist.exe','/FI','IMAGENAME eq OctaneServer.exe','/FO','CSV','/NH'],capture_output=True,text=True,timeout=2,creationflags=flags,shell=False)
    if result.returncode:raise RuntimeError('Cannot check existing Octane servers; start the server from its native panel.')
    return any(row and row[0].lower()=='octaneserver.exe' for row in csv.reader(io.StringIO(result.stdout)))

def _native_server_path():
    """32.x removed the executable preference; use its exact installed version."""
    import octane
    version=tuple(octane.bl_info.get('version', ()))
    if len(version)<2 or version[0]<32 or os.name!='nt':return ''
    suffix='%d.%d'%version[:2]
    root=Path(os.environ.get('ProgramFiles',r'C:\Program Files'))
    # Avoid choosing between different license editions or SDK versions.
    matches=[root/('OctaneServer'+edition+suffix)/'OctaneServer.exe'
             for edition in ('Prime','Studio')]
    matches=[p for p in matches if p.is_file()]
    if len(matches)==1:return str(matches[0])
    raise RuntimeError('Start the matching Octane %s server from its native panel; no unique matching local installation was found.'%suffix)

def _settings():
    import bpy
    from octane.utils import utility
    prefs=utility.get_preferences()
    if prefs is None:raise RuntimeError('Enable the native Octane add-on first.')
    host=str(getattr(prefs,'octane_server_address','') or 'localhost')
    # Match native Octane's local-address normalization. Its Windows server can
    # listen on IPv6 localhost while preferences retain the IPv4 loopback text.
    if host=='127.0.0.1':host='localhost'
    port=int(getattr(prefs,'octane_addon_server_port',5130))
    configured=getattr(prefs,'octane_addon_server_executable_path','')
    if not hasattr(prefs,'octane_addon_server_executable_path'):
        configured=_native_server_path()
    return host,port,bpy.path.abspath(configured) if configured else ''

def _render_running():
    import bpy
    return bool(bpy.app.is_job_running('RENDER'))

def _start_if_needed(host,port,configured):
    global _process
    if _reachable(host,port):return True
    if _render_running():raise RuntimeError('Octane is rendering. Wait until the current render finishes before importing.')
    if host.lower() not in ('localhost','127.0.0.1','::1'):
        raise RuntimeError('The configured remote Octane server is not reachable. Start it on '+host+'.')
    if _process is not None and _process.poll() is None:return False
    _process=None
    if _server_process_exists():
        # It may have been started from the native panel moments ago. Wait for
        # that process within the same deadline, never launch a second one.
        return False
    exe=_resolve_executable(configured)
    startup=None
    if os.name=='nt':
        startup=subprocess.STARTUPINFO();startup.dwFlags|=subprocess.STARTF_USESHOWWINDOW;startup.wShowWindow=0
    flags=(getattr(subprocess,'CREATE_NO_WINDOW',0)|getattr(subprocess,'CREATE_NEW_PROCESS_GROUP',0)) if os.name=='nt' else 0
    _process=subprocess.Popen([str(exe)],cwd=str(exe.parent),stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,close_fds=True,shell=False,startupinfo=startup,creationflags=flags)
    return False

def ensure_ready(timeout=STARTUP_TIMEOUT_SECONDS):
    """Bounded pre-import wait; called before any imported scene data is made."""
    if _render_running():raise RuntimeError('Wait until the current render finishes before importing.')
    host,port,path=_settings()
    if _start_if_needed(host,port,path):return True
    deadline=time.monotonic()+max(0,float(timeout))
    while time.monotonic()<deadline:
        if _reachable(host,port):return True
        if _process is not None and _process.poll() is not None:
            raise RuntimeError('The configured Octane server exited before becoming ready. Start it from the native Octane Server panel to inspect its message.')
        time.sleep(.15)
    raise RuntimeError('The configured Octane server did not become ready within %.0f seconds. Check the native Octane Server panel, then retry the import.'%timeout)

def _timer():
    global _deadline,_last_error
    import bpy
    if not _registered:return None
    if _render_running():return 1.0
    # Native Octane performs RPC work while loading its nodes, before load_post
    # timers can run. The outgoing scene's engine says nothing about the file
    # about to be opened, so prepare the configured enabled runtime eagerly.
    try:
        host,port,path=_settings()
        if _reachable(host,port):_deadline=0;return None
        if not _deadline:
            _deadline=time.monotonic()+STARTUP_TIMEOUT_SECONDS
            _start_if_needed(host,port,path)
        if time.monotonic()<_deadline:return .25
        raise RuntimeError('Octane server startup timed out. Check the native Octane Server panel.')
    except Exception as exc:
        message=str(exc)
        if message!=_last_error:print('C2M Octane startup: '+message,flush=True);_last_error=message
        _deadline=0;return None

def _queue(*args):
    global _deadline
    import bpy
    _deadline=0
    if _registered and not bpy.app.background and not bpy.app.timers.is_registered(_timer):
        bpy.app.timers.register(_timer,first_interval=.1)

def _before_load(*args):
    """GUI file loads must have a listener before native Octane node init."""
    global _last_error
    import bpy
    if not _registered or bpy.app.background:return
    if _render_running():return
    try:
        ensure_ready(timeout=STARTUP_TIMEOUT_SECONDS)
    except Exception as exc:
        message=str(exc)
        if message!=_last_error:print('C2M Octane pre-load: '+message,flush=True);_last_error=message

def register():
    global _registered
    import bpy
    if bpy.app.background:return
    _registered=True
    bpy.app.handlers.persistent(_queue)
    bpy.app.handlers.persistent(_before_load)
    if _before_load not in bpy.app.handlers.load_pre:bpy.app.handlers.load_pre.insert(0,_before_load)
    if _queue not in bpy.app.handlers.load_post:bpy.app.handlers.load_post.append(_queue)
    _queue()

def unregister():
    global _registered,_deadline
    import bpy
    _registered=False;_deadline=0
    while _before_load in bpy.app.handlers.load_pre:bpy.app.handlers.load_pre.remove(_before_load)
    while _queue in bpy.app.handlers.load_post:bpy.app.handlers.load_post.remove(_queue)
    if bpy.app.timers.is_registered(_timer):bpy.app.timers.unregister(_timer)


