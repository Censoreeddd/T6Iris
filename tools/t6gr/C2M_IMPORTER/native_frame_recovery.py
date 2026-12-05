"""Temporary C2M-local bounded native recovery for exact Octane31.13.

Verified scopes: native eight-frame animation with injected fence rejection;
native three-frame red/green/blue proof with an injected frame2 pass43 stall,
explicit cancelled result before teardown, fresh fenced retry and GREENframe2.
The pass deadline is120seconds since DenoisedBeauty43 readback starts.
One shared cold retry budget covers both fence rejection and pass timeout.
No987-frame completion or bounded long-run memory has been established.

Does nothing on import. C2M registration installs reversible wrappers only
when the Octane version and source hashes match this tested integration.
install() adds reversible in-memory wrappers; no installed Octane file edits.
Only scenes with scene['c2m_native_frame_recovery']=True participate, and only
native FINAL animation sessions. One fresh-native-session retry per frame.

Fence recovery occurs before native begin_result(). Pass43 recovery cancels
the owned result without merging before teardown. An exact-source AST copy
instruments ONLY the begin_result/end_result call sites because inherited
RNA method lookup bypassed class-assigned wrappers in the first tiny proof.
All sampling, synchronization and export code remains from native31.13.
This is temporary version/hash-gated integration, not an official Octane fix. Native
material correctness and full-animation approval remain separate checks.
"""
import functools
import hashlib
from pathlib import Path
import threading
import time
import math
import weakref
import ast
import inspect
import textwrap

_local=threading.local()
_originals=[]
_INHERITED=object()
EVENTS=[]
REGISTRATION_WARNING=''
EXPECTED={
    '__init__.py':'255fa7b445a5a2f2bbefc24573cbccc00d1cbdf0c1f4f3e0e52a06f09684ed43',
    'core/session.py':'a819959a0c3a26f4c0e8899b8ec5716186c2ac6c5288ebf95196b012d5266234',
    'core/frame_buffer.py':'bd59c509d021aff9ff6d9b34537cae1eead68985bc5d0d665da996cbcda518bb',
}


class RetryNativeFrameFence(Exception):
    """Not RuntimeError: bypasses native late render-result error handler."""


class RetryNativePassTimeout(RetryNativeFrameFence):
    pass


def _session_engine(session):
    reference=getattr(session,'engine_weakref',None)
    return reference() if reference else None


def _event(kind,**values):
    EVENTS.append({'event':kind,'time':time.time(),**values})


def _require_native_function_source(function,path):
    if Path(function.__code__.co_filename).resolve()!=Path(path).resolve():
        raise RuntimeError('Native render_layer was replaced; refusing AST instrumentation')
    module=ast.parse(Path(path).read_text(encoding='utf-8'))
    owner=next(n for n in module.body if isinstance(n,ast.ClassDef) and n.name=='OctaneRender')
    original=next(n for n in owner.body if isinstance(n,ast.FunctionDef) and n.name=='render_layer')
    supplied=ast.parse(textwrap.dedent(inspect.getsource(function))).body[0]
    if ast.dump(original,include_attributes=False)!=ast.dump(supplied,include_attributes=False):
        raise RuntimeError('Native render_layer source differs from hash-verified file')


def _instrument_result_calls(function,begin_capture,end_capture):
    """Only rewrite two exact call sites; never mutate the installed file."""
    tree=ast.parse(textwrap.dedent(inspect.getsource(function)))
    counts={'begin_result':0,'end_result':0}
    class Capture(ast.NodeTransformer):
        def visit_Call(self,node):
            self.generic_visit(node)
            target=node.func
            if (isinstance(target,ast.Attribute) and isinstance(target.value,ast.Name)
                    and target.value.id=='self' and target.attr in counts):
                counts[target.attr]+=1
                replacement=ast.Call(func=ast.Name(id='_C2M_CAPTURE_'+target.attr,ctx=ast.Load()),
                    args=[ast.Name(id='self',ctx=ast.Load()),*node.args],keywords=node.keywords)
                return ast.copy_location(replacement,node)
            return node
    Capture().visit(tree)
    if counts!={'begin_result':1,'end_result':1}:
        raise RuntimeError('Unexpected native RenderResult call shape: '+str(counts))
    ast.fix_missing_locations(tree)
    namespace=dict(function.__globals__)
    # Only mocks have closures; real hash-verified native code has none.
    namespace.update({name:cell.cell_contents for name,cell in
                      zip(function.__code__.co_freevars,function.__closure__ or ())})
    namespace['_C2M_CAPTURE_begin_result']=begin_capture
    namespace['_C2M_CAPTURE_end_result']=end_capture
    exec(compile(tree,'<C2M exact31.13 RenderResult capture>','exec'),namespace)
    return namespace[function.__name__]


def install():
    if _originals:
        return
    import octane
    from octane.core.session import RenderSession
    from octane.core.resource_cache import ResourceCache
    from octane.core.client import OctaneBlender
    from octane.core.frame_buffer import RenderDrawData
    from octane.utils import consts,logger,runtime_globals
    root=Path(octane.__file__).parent
    if tuple(octane.bl_info['version'])!=(31,13,0):
        raise RuntimeError('Fence recovery candidate requires exact31.13.0')
    for name,expected in EXPECTED.items():
        if hashlib.sha256((root/name).read_bytes()).hexdigest()!=expected:
            raise RuntimeError('Unrecognized Octane source; refusing recovery adapter: '+name)
    original_layer=octane.OctaneRender.render_layer
    _require_native_function_source(original_layer,root/'__init__.py')
    original_begin=RenderSession.begin_animation_frame
    original_commit=RenderSession.commit_animation_frame
    original_start=RenderSession.start_render
    original_draw_init=RenderDrawData.__init__
    original_draw_update=RenderDrawData.update_render_result
    def call_begin(engine,*args,**kwargs):
        return engine.begin_result(*args,**kwargs)

    def call_end(engine,*args,**kwargs):
        return engine.end_result(*args,**kwargs)

    def begin_result(engine,*args,**kwargs):
        result=call_begin(engine,*args,**kwargs)
        context=getattr(_local,'context',None)
        if context and context['engine'] is engine:
            if context.get('result') is not None:
                raise RuntimeError('Recovery scope already owns a RenderResult')
            context['result']=result
            _event('result_opened',frame=context['frame'],retry=context['retry'])
        return result

    def end_result(engine,result,*args,**kwargs):
        context=getattr(_local,'context',None)
        try:
            return call_end(engine,result,*args,**kwargs)
        finally:
            if context and context['engine'] is engine and context.get('result') is result:
                context['result']=None

    def cancel_result(engine,context):
        result=context.get('result')
        if result is not None:
            # Clear ownership first: no second end_result on an invalid RNA
            # object, even if cancellation itself reports an error.
            context['result']=None
            call_end(engine,result,cancel=True,do_merge_results=False)
            _event('result_cancelled',frame=context['frame'],retry=context['retry'],
                   cancel=True,do_merge_results=False)

    instrumented_layer=_instrument_result_calls(original_layer,begin_result,end_result)

    @functools.wraps(original_draw_init)
    def draw_init(draw,pass_id,*args,**kwargs):
        original_draw_init(draw,pass_id,*args,**kwargs)
        context=getattr(_local,'context',None)
        draw._c2m_recovery_pass_id=int(pass_id)
        draw._c2m_recovery_owner=weakref.ref(context['engine']) if context else None
        draw._c2m_recovery_wait_start=None

    @functools.wraps(original_draw_update)
    def draw_update(draw,*args,**kwargs):
        context=getattr(_local,'context',None)
        reference=getattr(draw,'_c2m_recovery_owner',None)
        scoped=bool(context and reference and reference() is context['engine']
                    and getattr(draw,'_c2m_recovery_pass_id',None)==43)
        if scoped and draw._c2m_recovery_wait_start is None:
            draw._c2m_recovery_wait_start=time.monotonic()
            _event('denoise_readback_started',frame=context['frame'],retry=context['retry'])
        updated=original_draw_update(draw,*args,**kwargs)
        if not scoped:
            return updated
        maximum=draw.max_samples_per_pixel
        ready=bool(updated and maximum>0 and draw.tonemapped_samples_per_pixel>=maximum
                   and not draw.has_pending_updates)
        if ready:
            _event('denoise_readback_complete',frame=context['frame'],retry=context['retry'],samples=maximum)
            return True
        elapsed=time.monotonic()-draw._c2m_recovery_wait_start
        if elapsed>=context['pass_timeout']:
            _event('denoise_readback_timeout',frame=context['frame'],retry=context['retry'],seconds=elapsed)
            raise RetryNativePassTimeout('DenoisedBeauty43 readback exceeded %.3fs' % context['pass_timeout'])
        # Do not let native 0/0 or intermediate pass data complete the frame.
        return False

    def context_for(session):
        context=getattr(_local,'context',None)
        return context if context and _session_engine(session) is context['engine'] else None

    @functools.wraps(original_begin)
    def begin(session,frame):
        accepted=original_begin(session,frame)
        context=context_for(session)
        if context and not accepted:
            # Require a fresh valid fence even if native cold rendering would
            # otherwise tolerate a Server without frame-fence support.
            raise RetryNativeFrameFence('Native BEGIN rejected frame '+str(frame))
        if context and context['retry']:
            _event('fresh_begin_accepted',frame=frame)
        return accepted

    @functools.wraps(original_commit)
    def commit(session,frame):
        change=original_commit(session,frame)
        if context_for(session) and change is None:
            raise RetryNativeFrameFence('Native COMMIT rejected frame '+str(frame))
        context=context_for(session)
        if context and context['retry']:
            _event('fresh_commit_accepted',frame=frame,min_change_level=change)
        return change

    @functools.wraps(original_start)
    def start(session,*args,**kwargs):
        context=context_for(session)
        if context and context['retry']:
            kwargs['resource_cache_type']=consts.ResourceCacheType.NONE
        return original_start(session,*args,**kwargs)

    @functools.wraps(original_layer)
    def layer(engine,depsgraph,scene,view_layer,width,height):
        original_scene=depsgraph.scene
        if (not engine.is_animation
                or not original_scene.get('c2m_native_frame_recovery',False)):
            return original_layer(engine,depsgraph,scene,view_layer,width,height)
        if getattr(_local,'context',None) is not None:
            raise RuntimeError('Nested native recovery scope is not supported')
        layer_name=view_layer.name
        frame=original_scene.frame_current
        pass_timeout=float(original_scene.get('c2m_denoise_readback_timeout',120.0))
        if not math.isfinite(pass_timeout) or pass_timeout<=0:
            raise RuntimeError('Denoise readback deadline must be finite and positive')
        context={'engine':engine,'retry':False,'frame':frame,'result':None,'pass_timeout':pass_timeout}
        _local.context=context
        try:
            try:
                return instrumented_layer(engine,depsgraph,scene,view_layer,width,height)
            except RetryNativeFrameFence as first_error:
                reason=str(first_error)
                # Drop failed native stack/draw-data references before ending
                # its result. Otherwise traceback locals retain RenderPass RNA.
                first_error.__traceback__=None
                first_error.__context__=None
                cancel_result(engine,context)
                if engine.test_break():
                    raise RuntimeError('Native animation cancelled during frame recovery') from first_error
                valid,server_id,detail=OctaneBlender().check_server_validity(500)
                if not valid or server_id!=engine.final_render_server_id:
                    raise RuntimeError('Frame recovery requires the same reachable Octane Server: '+str(detail)) from first_error
                logger.warning('Retrying native frame %s once with a fresh session: %s' % (frame,reason))
                _event('cold_retry_started',frame=frame,reason=reason)
                engine.update_stats('', 'Rebuilding Octane session for frame '+str(frame))
                # Native teardown waits for stop acknowledgement. Never kill or
                # restart a shared server, and never overlap a second client.
                old=engine.session
                old.stop_render(keep_scene=False)
                old.clear()
                ResourceCache().reset(None)
                runtime_globals.update_static_front_projection_transform(None)
                engine.create_session()
                engine.session.session_type=consts.SessionType.FINAL_RENDER
                engine.session.init_scene_from_resource_cache()
                context['retry']=True
                # The first sync may have evaluated motion-blur subframes,
                # invalidating the previous scene/layer RNA pointers.
                fresh_scene=depsgraph.scene_eval
                fresh_layer=fresh_scene.view_layers.get(layer_name)
                if fresh_layer is None or depsgraph.scene.frame_current!=frame:
                    raise RuntimeError('Frame/view layer changed during native recovery')
                try:
                    return instrumented_layer(engine,depsgraph,fresh_scene,fresh_layer,width,height)
                except RetryNativeFrameFence as second_error:
                    reason=str(second_error)
                    second_error.__traceback__=None
                    second_error.__context__=None
                    cancel_result(engine,context)
                    _event('cold_retry_failed',frame=frame,reason=reason)
                    message='Fresh native frame failed; shared retry budget exhausted; no export: '+reason
                    if hasattr(engine,'error_set'):
                        engine.error_set(message)
                    if hasattr(engine,'report'):
                        engine.report({'ERROR'},message)
                    raise RuntimeError(message) from second_error
        finally:
            _local.context=None

    for owner,name,replacement in ((RenderSession,'begin_animation_frame',begin),
            (RenderSession,'commit_animation_frame',commit),(RenderSession,'start_render',start),
            (RenderDrawData,'__init__',draw_init),(RenderDrawData,'update_render_result',draw_update),
            (octane.OctaneRender,'render_layer',layer)):
        previous=owner.__dict__.get(name,_INHERITED)
        _originals.append((owner,name,previous,replacement))
        setattr(owner,name,replacement)


def uninstall():
    for owner,name,previous,replacement in reversed(_originals):
        if getattr(owner,name) is replacement:
            if previous is _INHERITED:
                delattr(owner,name)
            else:
                setattr(owner,name,previous)
    _originals.clear()


def register_optional():
    """Unsupported Octane builds keep the normal importer fully available."""
    global REGISTRATION_WARNING
    try:
        install()
        REGISTRATION_WARNING=''
        return True
    except Exception as error:
        uninstall()
        REGISTRATION_WARNING=str(error)
        print('C2M: native animation recovery unavailable: '+REGISTRATION_WARNING,flush=True)
        return False


def enable_for_import(scene):
    """Opt in only a scene successfully imported through the C2M operator."""
    if _originals:
        scene['c2m_native_frame_recovery']=True
        return True
    return False
