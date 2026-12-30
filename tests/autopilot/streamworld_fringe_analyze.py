"""Read back one offline map load. No game dependencies or desktop controls."""
from __future__ import annotations

import re
import math

import atmosphere_run

# Data left by the previous mission between NEXT and PreloadMap cannot
# stand in for a new solution or a new material binding.
BEGIN = re.compile(r'\bSTREAMWORLD (?:map|footprint|underground) ([\w-]+)(?=:| )')
LIVE = re.compile(r'\bSTREAMWORLD live on ([\w-]+):')
POOL = re.compile(r'\bSTREAMWORLD map ([\w-]+): .*?, (\d+) blocks \((\d+) in the ring\)')
ATLAS_RELEASE = re.compile(r'\bSWATLAS released colour=(\d+) normal=(\d+)')
ATLAS_PENDING = 'no verified streaming colour/normal binding'
FOOTPRINT = re.compile(r'\bSTREAMWORLD footprint ([\w-]+) kind=(\d+) full=(\d+) region=\(([^)]+)\) '
                       r'samples=(\d+)x(\d+) mask=(\d+)')
RAY = re.compile(r'STREAMWORLD under the player \(([-.\d]+), ([-.\d]+)\): ray ([-.\d]+) '
                 r'\((a pool block|not a pool block)\) sample ([-.\d]+) surface ([-.\d]+): '
                 r'ray-sample ([-.\d]+) ray-surface ([-.\d]+).*?feet ([-.\d]+)')
# Bare diagnostics and numeric counters are different kinds of evidence.
# In particular "wards_refused=0", "failed=0" and "0 refused" occur
# in healthy sessions, even before the first terrain survey completes.
FAULT = re.compile(
    r'CRASH unhandled|SWATLAS (?:unavailable|archive release failed)|'
    r'STREAMWORLD (?:refused|.*?(?:\bfailed\b(?![= ]0)|unusable|cannot load|incomplete conversion|'
    r'private atlas hook unavailable|building plan differs|could not be built|could not be put on|'
    r'no slot this tick|out of memory|not in world|already registered, refused|[1-9]\d* refused, the queue full))|'
    r'SWPROP .*?(?:\b(?:failed|stuck|leaked_bodies|reg_orphans|wards_refused)=[1-9]\d*|'
    r'missing or incompatible|\brefused\b(?![= ]0)|not attached|install is broken|could not be laid out|'
    r'CreateThread failed|are lost|not read \(|no props \(install|not recorded|no room among the leftovers|'
    r'stands though the room has it destroyed|out of memory)|SWRUN (?:request )?refused|'
    r'TERRAINDIG instance \d+.*?none of \d+ height fields|GPUFX .*device lost')


def _values(line: str) -> dict:
    return {name: float(v) if '.' in v else int(v) for name, v in re.findall(r'\b(\w+)=(-?\d+(?:\.\d+)?)', line)}


def _scene(rows: list[str]) -> list[str]:
    start = next((i for i, line in enumerate(rows) if BEGIN.search(line)), None)
    return rows[start:] if start is not None else []


def ready(text: str, name: str, cave: bool) -> bool:
    """Wait for the expected map's own wind sample, never the outgoing scene."""
    start = next((m.start() for m in BEGIN.finditer(text) if m[1].upper() == name), None)
    if start is None:
        return False
    marker = f'STREAMWORLD underground {name}:' if cave else f'STREAMWORLD live on {name}:'
    return text.find(marker, start) >= 0 and text.find('WIND map serial=', start) >= 0


def colour_consumer(text: str, prefix: str, requested: str) -> dict:
    """Separate a shader inventory, covered byte comparison and actual native publishing."""
    if prefix=='UI12' and requested=='survey':
        from native_pass_check import ui_survey
        return ui_survey(text)
    if prefix=='MESHCOLOR12' and requested in ('joint','jointproof'):
        from mesh_colour_evidence import verify_mesh_colour
        return verify_mesh_colour(text,requested)
    publish_requested = requested=='native'
    if prefix not in ('UI12','MESHCOLOR12') or requested not in ('inspect','proof','native'):
        raise ValueError('unknown renderer probe')
    issues,proofs,submitted,stats = [],[],[],{}
    is_ui = prefix=='UI12'
    init = 'installed=1' if is_ui else 'inspect='
    publish = 'fullscreen submitted=' if is_ui else 'submitted '
    active,approved = False,False
    proved_source = None
    generations = []
    last_view = 0
    renewed, pending = 0, False
    attempts = 0
    started = 0
    for line in text.splitlines():
        if prefix+' ' not in line:
            continue
        body = line.split(prefix+' ',1)[1]
        v = dict(re.findall(r'\b(\w+)=([^\s]+)',body))
        try:
            if body.startswith(init):
                started+=1
                if is_ui:
                    active = v['verified']=='1' and v['mode']==requested
                elif requested=='inspect':
                    active = v['inspect']=='1'
                else:
                    active = (v['inspect']=='0' and v['proof']=='1' and int(v['publish'])==int(publish_requested)
                              and v.get('joint','0')=='0')
            elif body.startswith('coverage '):
                stats = {k:int(n) for k,n in v.items() if n.isdecimal()}
                if (stats.get('native',0)>stats.get('draws',0) or stats.get('nativeIndices',0)>stats.get('indices',0)
                        or stats.get('full',0)>stats.get('requests',0)):
                    issues.append('inconsistent coverage')
            elif not is_ui and body.startswith('departed '):
                if not active or int(v['view'])<last_view or int(v['total'])<1:
                    issues.append('invalid model retirement')
                approved = False
                last_view = int(v['view'])
            elif not is_ui and body.startswith('rebind '):
                taken,restored,number,view = (int(v[k]) for k in ('captured','replayed','generation','view'))
                if (not active or not approved or pending or not publish_requested or number!=len(generations)+1 or
                        view<last_view or taken<0 or restored!=taken):
                    issues.append('unverified geometry or texture replacement')
                generations.append(dict(number=number,view=view,captured=taken,replayed=restored,
                                        reason=v.get('reason','unknown')))
                approved=False
                pending=True
                last_view=view
            elif body.startswith('proof '):
                attempts+=1
                approved = False
                if not active or requested=='inspect':
                    issues.append('unexpected proof')
                if int(v['hr'],16) or int(v['different']):
                    issues.append('proof error or differing output')
                if is_ui:
                    width,height = map(int,v['extent'].split('x'))
                    changed,written_z = map(int,v['changed'].split('/'))
                    colour_bytes = {2:16,10:8,11:8,24:4,26:4,28:4,29:4,34:4,41:4,54:2,56:2,
                                    61:1,87:4,91:4}[int(v['colour'])]
                    z_bytes = {0:0,40:4,55:2}[int(v['depth'])]
                    size = int(v['compared'])
                    coverage = changed+written_z
                    source = int(v.get('directSource','0'))
                    if source not in (0,1):
                        issues.append('invalid mask source identity')
                    if v['approved']=='1':
                        proved_source = (source,v['colour'],v['depth'],v.get('src'))
                        approved = (v['consumed']=='1' and v['result']=='identical' and
                                    v['samples']=='1' and min(changed,written_z)>=0 and
                                    0<coverage<=size==width*height*(colour_bytes+z_bytes))
                else:
                    width,height = map(int,v['size'].split('x'))
                    if int(v['view'])<last_view:
                        issues.append('out-of-order model colour proof')
                    last_view=int(v['view'])
                    size,coverage = int(v['bytes']),int(v['coverage'])
                    left,right = map(int,v['depth'].split('/'))
                    if v['qualified']=='1':
                        approved = (int(v['mask'],16)==int(v['delta'])==0 and left==right and left>=0 and
                                    v['status']=='identical' and int(v['draws'])>0 and int(v['indices'])>0 and
                                    0<coverage<=size==width*height*40)
                if int(v['different']) or int(v['hr'],16):
                    approved=False
                if approved:
                    proofs.append(dict(width=width,height=height,bytes=size,changes=coverage))
                elif v.get('approved',v.get('qualified'))=='1':
                    issues.append('incomplete byte proof')
            elif body.startswith(publish):
                count = int(v['submitted' if is_ui else 'batches'])
                if not publish_requested or not active or not approved or count<=0:
                    issues.append('submission without an active covered proof')
                if is_ui:
                    source = int(v.get('directSource','0'))
                    if (int(v['readback']) or v['known']!='1' or not 0<=int(v['reused'])<=count or
                            source not in (0,1) or (source,v['colour'],v['depth'],v.get('src'))!=proved_source or
                            int(v['copies'])!=(5 if int(v['depth']) else 3)-source):
                        issues.append('invalid mask handoff')
                elif (v['shared']!='7F' or v['directDepth']!='0' or int(v['draws'])<=0 or int(v['indices'])<=0):
                    issues.append('invalid model colour handoff')
                if not is_ui:
                    view = int(v['view'])
                    if view<last_view or (submitted and count<=submitted[-1]):
                        issues.append('unordered native model publication')
                    if pending and approved:
                        renewed+=1
                        pending=False
                    last_view=view
                submitted.append(count)
            elif body.startswith('stopped '):
                issues.append('native publishing stopped')
                approved=False
        except (KeyError,ValueError):
            issues.append('malformed renderer accounting')
    if not active or started!=1:
        issues.append('missing verified installation')
    if requested!='inspect' and not proofs:
        issues.append('missing nonempty colour evidence')
    if publish_requested and not submitted:
        issues.append('no actual native submissions')
    if not is_ui and (pending or renewed!=len(generations)):
        issues.append('material changed without fresh proof and resumption')
    if requested=='inspect' and not stats.get('draws'):
        issues.append('no observed draws')
    return dict(verified=not issues,problems=[f'{prefix} {e}' for e in sorted(set(issues))],
                mode=requested,proofs=proofs,attempts=attempts,reports=len(submitted),last=submitted[-1] if submitted else 0,
                stats=stats,rebinds=generations,renewed=renewed,merged_proofs=0,merged_reports=0,excluded=[])


def field_batch_evidence(text: str) -> dict:
    """Require a visible same-frame proof before the first committed colour batch."""
    from field_colour_availability import field_colour_availability, verify_leaf_stream
    if 'FIELDCOLOR12 leafStream=' in text:
        return verify_leaf_stream(text)
    issues, members, proofs, commits = [], [], [], []
    active = False
    size = 0
    sampled_extent = None
    approved = None
    for line in text.splitlines():
        if 'FIELD12 pass=1 ' in line:
            surface = re.search(r'\brtv=7/26 dsv=40/\d+/\d+ (\d+)x(\d+) samples=1\b', line)
            sampled_extent = (int(surface[1]),int(surface[2])) if surface else None
            size = int(surface[1])*int(surface[2])*40 if surface else 0
        if 'FIELDCOLOR12 ' not in line:
            continue
        body = line.split('FIELDCOLOR12 ',1)[1]
        values = dict(re.findall(r'\b(\w+)=([^\s]+)',body))
        try:
            if body.startswith('resources='):
                active = all(values.get(k)=='1' for k in ('resources','batches','requested'))
            elif body.startswith('batchMember '):
                sample = [int(values[k]) for k in ('live','private11','private12')]
                members.append(dict(index=int(values['i']),shader=values['ps'],indices=int(values['indices']),
                                    samples=sample))
            elif body.startswith('batchProof '):
                draws,total = map(int,values['draws'].split('/'))
                visible = sum(m['samples'][0] for m in members)
                mask = int(values['shaderMask'])
                approved = None
                if values['approved']=='1':
                    # Keep old captures dependent on an independent pass=1
                    # observation. New releases carry the checked render target
                    # extent with this exact proof, even without GpuFxProbe.
                    checked_size=size
                    if 'extent' in values:
                        w,h=map(int,values['extent'].split('x'))
                        if not 0<min(w,h)<=max(w,h)<=16384:
                            raise ValueError('invalid field extent')
                        checked_size=w*h*40
                        if sampled_extent is not None and sampled_extent!=(w,h):
                            issues.append('target differs from sampled render surface')
                    if (not active or not checked_size or int(values['bytes'])!=checked_size or
                            not 0<int(values['coverage'])<=checked_size or not 2<=total<=8 or mask<=0 or
                            draws!=total or len(members)!=total or
                            [m['index'] for m in members]!=list(range(total)) or
                            any(m['indices']<=0 or not re.fullmatch(r'[0-9A-F]{8}',m['shader']) or
                                len(set(m['samples']))!=1 or m['samples'][0]<=0 for m in members) or
                            sum(m['indices'] for m in members)!=int(values['indices']) or
                            values['samples']!='/'.join([str(visible)]*3) or values['masks']!='00/00/00' or
                            values['different']!='0/0/0' or int(values['inputDiff'],16) or int(values['hr'],16) or
                            values['ready']!='7F' or values['input']!='03' or values['output']!='00' or
                            values['result']!='complete'):
                        issues.append('incomplete or inconsistent live colour proof')
                    else:
                        approved = (draws,mask,int(values['indices']))
                        proofs.append(dict(draws=draws,indices=approved[2],samples=visible,
                                           compared=checked_size,members=members))
                elif values.get('different')!='0/0/0' or int(values.get('inputDiff','0'),16):
                    issues.append('live colour proof found differing output')
                members = []
            elif body.startswith('batchSubmit '):
                if not approved:
                    issues.append('colour submission before a valid proof')
                    continue
                n,mask,indices = approved
                g = int(values['groups'])
                if (g<=0 or (commits and g<=commits[-1]['groups']) or not active or
                        int(values['draws'])!=g*n or int(values['indices'])!=g*indices or
                        values['group']!=f'{n}/{n}' or int(values['shaderMask'])!=mask or
                        values['input']!='03' or values['output']!='7F' or values['depthCopies']!='2' or
                        values['committed']!='1' or values['status']!='active' or int(values['hr'],16) or
                        int(values['replayed']) or int(values.get('readback','0')) or
                        not 0<=int(values.get('reusedLists','0'))<=g):
                    issues.append('unverified or replayed terrain colour submission')
                commits.append({k:int(values[k]) for k in ('groups','draws','indices','packed','replayed',
                                                           'reusedLists','readback') if k in values})
        except (ValueError,KeyError):
            issues.append('malformed terrain colour accounting')
    if members or not proofs or not commits:
        issues.append('missing complete proof and real terrain colour submission')
    return dict(verified=not issues,problems=issues,proofs=proofs,observations=len(commits),
                availability=field_colour_availability(text),
                last=commits[-1] if commits else {})


def mesh_evidence(text: str, mode: str = '', clip: str = '') -> dict:
    """Keep the real submission counter separate from a successful comparison."""
    issues, totals, proofs = [], {}, []
    samples = {0:0,3:0}
    submits = {0:0,3:0}
    mixed_proofs = 0
    installed = None
    joint = mode.startswith('joint')
    clipped = clip in ('1','focus')
    focus = clip=='focus'
    all_clip = {0:0,3:0}
    for line in text.splitlines():
        if 'MESH12 ' not in line:
            continue
        line = line.split('MESH12 ',1)[1]
        kind = line.partition(' ')[0]
        if kind not in ('installed=1','installed=0','coverage','proof','submitted'):
            continue
        fields = dict(re.findall(r'\b(\w+)=([^\s]+)',line))
        try:
            if kind.startswith('installed='):
                if installed is not None or fields['installed']!='1' or fields['verified']!='1':
                    issues.append('unverified or duplicate native model hooks')
                installed = fields
                joint = joint or fields.get('joint')=='1'
                if clipped and (fields.get('clip')!='1' or fields.get('focus')!=str(int(focus))):
                    issues.append('unconfirmed alpha test mode')
                clipped = clipped or fields.get('clip')=='1'
                focus = focus or fields.get('focus')=='1'
                if joint and (fields.get('joint')!='1' or fields.get('grouping')!='1/1'):
                    issues.append('missing combined terrain and model submission hooks')
                continue
            p = int(fields['pass'])
            if p not in (0,3) or not installed:
                raise ValueError()
            if kind=='coverage':
                row = {k:int(fields[k]) for k in ('views','models','seenDraws','seenIndices','accepted','batches',
                       'native','nativeIndices','replayed','refused','tests','exact','proof')}
                if joint:
                    row.update({k:int(fields[k]) for k in ('fieldSeen','fieldIndices','fieldAccepted',
                               'fieldNative','fieldNativeIndices','mixed','mixedExact')})
                    if 'fieldReplayed' in fields:
                        row['fieldReplayed']=int(fields['fieldReplayed'])
                    if (row['fieldNative']+row.get('fieldReplayed',0)>row['fieldAccepted'] or
                            row['fieldAccepted']>row['fieldSeen'] or row['fieldNativeIndices']>row['fieldIndices'] or
                            row['mixedExact']>row['mixed'] or row['mixed']>row['batches'] or
                            bool(row['fieldNative'])!=bool(row['fieldNativeIndices']) or (row['proof'] and row['fieldNative'])):
                        issues.append(f'inconsistent combined terrain pass {p} counters')
                if clipped:
                    row.update({k:int(fields[k]) for k in ('cutouts','cutoutNative','cutoutExact','textures')})
                    if (row['cutouts']>row['accepted'] or row['cutoutNative']>min(row['native'],row['cutouts']) or
                            row['cutoutExact']>row['exact'] or (row['cutouts'] and not row['textures'])):
                        issues.append(f'inconsistent cutout counters for pass {p}')
                for k in ('reusedLists','savedGeometry','merged','depthBytes','owners'):
                    if k in fields:
                        row[k]=int(fields[k])
                prev = totals.get(p,{})
                if (any(v<prev.get(k,0) for k,v in row.items()) or row['views']<=prev.get('views',0) or
                        row['native']+row['replayed']>row['accepted']+(row.get('fieldAccepted',0)-row.get('fieldNative',0) if 'fieldReplayed' not in row else 0) or row['accepted']>row['seenDraws'] or
                        row['nativeIndices']>row['seenIndices'] or row['exact']>row['tests'] or
                        bool(row['native'])!=bool(row['nativeIndices']) or fields['proof']!=installed['proof'] or
                        (row['proof'] and row['native'])):
                    issues.append(f'inconsistent model pass {p} counters')
                if row['seenDraws']:
                    row['pct'] = round(100*row['native']/row['seenDraws'],4)
                if row.get('fieldSeen'):
                    row['field_pct'] = round(100*row['fieldNative']/row['fieldSeen'],4)
                totals[p] = row
                continue
            if int(fields['count'])<=0 or int(fields['indices'])<=0 or int(fields['view'])<=0:
                raise ValueError()
            terrain = int(fields['field']) if joint else 0
            model = int(fields['model']) if joint else int(fields['count'])
            if terrain<0 or model<0 or terrain+model!=int(fields['count']):
                issues.append('invalid field and model breakdown')
            cutouts = int(fields['cutouts']) if clipped else 0
            if cutouts<0 or cutouts>model or (cutouts and int(fields.get('textures','0'))<=0):
                issues.append('invalid cutout resources or draw count')
            if kind=='submitted':
                if fields['directDepth']!='0' or fields['copiedDepth']!='1' or installed['proof']!='0':
                    issues.append('shared host model depth write or invalid submission')
                submits[p]+=1
                continue
            a,b = map(int,fields['changed'].split('/'))
            state = re.search(r'\bstatus=(.*?) hr=',line)
            if (installed['proof']!='1' or a<0 or a!=b or int(fields['different']) or int(fields['hr'],16) or
                    fields['compared']!='1' or not state or state[1]!=('identical' if a else 'no coverage')):
                issues.append(f'nonidentical model depth at view {fields["view"]}')
            else:
                samples[p]+=int(a>0 and model>0)
                if a and cutouts==model and not terrain:
                    all_clip[p]+=1
                if focus and (cutouts!=int(fields['count']) or int(fields['cutoutExact'])!=all_clip[p]):
                    issues.append(f'cutout proof was mixed with other geometry in pass {p}')
                if a>0 and terrain and model and int(fields.get('mixedExact','0'))>0:
                    mixed_proofs+=1
            proofs.append(dict(stage=p,field=terrain,model=model,cutouts=cutouts,view=int(fields['view']),kinds=fields['kinds'],draws=int(fields['count']),
                               changed=a,reference=b,delta=int(fields['different'])))
        except (KeyError,ValueError):
            issues.append('malformed model depth evidence')
    if not installed or installed.get('proof') not in ('0','1'):
        issues.append('missing model depth hooks')
    else:
        is_proof = installed['proof']=='1'
        if mode and (mode.endswith('proof')!=is_proof):
            issues.append('unexpected model depth mode')
        for p,flag in ((0,'main'),(3,'shadow')):
            if installed.get(flag)!='1':
                continue
            row = totals.get(p,{})
            reached = (samples[p] and row.get('exact')) if is_proof else (submits[p] and row.get('native'))
            if not reached:
                issues.append(f'model pass {p} has no verified visible draw or native submission')
        if not totals:
            issues.append('missing model coverage counters')
        if focus and not any(all_clip.values()):
            issues.append('no visible isolated cutout proof')
        if clipped and not any(row.get('cutouts' if is_proof else 'cutoutNative') for row in totals.values()):
            issues.append('no alpha-tested geometry reached the requested path')
        if joint and not any(row.get('mixedExact') and mixed_proofs if is_proof else
                             row.get('mixed') and row.get('fieldNative') and row.get('native')
                             for row in totals.values()):
            issues.append('no verified combined model and terrain batch')
    return dict(verified=not issues,problems=issues,proofs=proofs,mode=mode,cutout_proofs=sum(all_clip.values()),
                passes={str(k):v for k,v in totals.items()},installed=installed)


def field_colour(text: str, requested: str = '', shared: bool = False) -> dict:
    """Compare the actually written MRTs. Empty depth coverage proves nothing."""
    issues = []
    rows = []
    extent = None
    proof_draws = set()
    matches = 0
    sweep = requested == 'sweep'
    private = bool(re.search(r'FIELD12 geometry probe installed=1 [^\n]*\bdepth=private\b',text))
    expected_targets = '7F' if private else 'FF'
    zproofs, published, depth_checks = 0, 0, 0
    steps, visible, hit_614 = [], 0, False
    replay = {}
    for line in text.splitlines():
        if sweep and 'FIELD12 zproof ' in line:
            z = dict(re.findall(r'\b(\w+)=([^\s]+)',line))
            zproofs+=1
            trace = re.fullmatch(r'(\d+)/(\d+)',z.get('samples',''))
            writes = re.fullmatch(r'(\d+)/(\d+)',z.get('changed',''))
            if (not trace or trace[1]!=trace[2] or not writes or writes[1]!=writes[2] or z.get('world')!='1' or
                    z.get('different')!='0' or z.get('hr')!='00000000' or
                    (private and (z.get('direct')!='0' or z.get('depthCopies') not in ('2','4')))):
                issues.append('invalid same-draw D32 comparison')
            if z.get('prior')=='dx12':
                published+=1
        if sweep and 'FIELDCOLOR12 initial ' in line:
            depth = dict(re.findall(r'\b(\w+)=([^\s]+)',line))
            depth_checks+=1
            if not extent or depth.get('bytes')!=str(extent//10) or any(depth.get(k)!='0' for k in
                    ('input12','dsv12','private11','shared11','beforeDraw','outputSharedVsPrivate')):
                issues.append('different depth inputs or outputs before colour comparison')
        if sweep and 'FIELDCOLOR12 replay ' in line:
            replay = dict(re.findall(r'\b(\w+)=([^\s]+)',line))
        if 'FIELD12 pass=1 ' in line:
            size = re.search(r'\brtv=7/26 dsv=40/\d+/\d+ (\d+)x(\d+) samples=1\b', line)
            extent = int(size[1])*int(size[2])*40 if size else None  # 7 colour planes + D32
        if 'FIELDCOLOR12 proof ' not in line:
            continue
        values = dict(re.findall(r'\b(\w+)=([^\s]+)',line))
        state = re.search(r'\bstatus=(.*?) hr=',line)
        status = state[1] if state else ''
        try:
            draw,coverage,compared,different = (int(values[k]) for k in ('draw','coverage','compared','different'))
            mask = int(values['mask'],16)
            clean = not (different or mask or int(values['hr'],16))
            original = values['original']=='1'
            if draw in proof_draws or draw<=0 or min(coverage,compared,different)<0:
                raise ValueError('invalid counters')
        except (ValueError,KeyError):
            issues.append('invalid field colour counters')
            continue
        proof_draws.add(draw)
        auto = values.get('auto') == '1'
        rows.append(dict(draw=draw,shader=values.get('ps'),status=status,coverage=coverage,compared=compared,
                         mask=mask,different=different,original=original,shared=values.get('ready')==expected_targets,
                         samples=values.get('passed'), indices=values.get('count')))
        if sweep:
            n = len(steps)
            step = values.get('step')
            steps.append(step)
            rows[-1].update(sweep_step=step, live_samples=replay.get('samples11'),
                            private_samples=replay.get('samplesPrivate11'))
            if (step!=str(n) or values.get('sweep')!='1' or not auto or
                    values.get('last')!=str(int(n==12)) or
                    (n and (values.get('ps')!='B0CB5EE3' or values.get('count')!='6144'))):
                issues.append(f'field sweep step {n} is missing, out of order or uses a different program')
            if coverage or replay:
                passed = values.get('passed','')
                if (not passed.isdecimal() or replay.get('ps')!=values.get('ps') or
                        replay.get('count')!=values.get('count') or replay.get('inputs')!='000' or
                        any(replay.get(k)!=passed for k in ('samples11','samplesPrivate11','samples12')) or
                        any(replay.get(k)!='00/0' for k in ('game12','game11','private12'))):
                    issues.append(f'field sweep draw {draw} does not match the live and private passes')
            elif values.get('passed')!='0':
                issues.append(f'field sweep draw {draw} lacks readback')
            replay = {}
        if not clean or not original or status not in ('identical','no coverage'):
            issues.append(f'field colour draw {draw} did not match all targets')
            continue
        if not coverage:
            if status!='no coverage':
                issues.append('field colour proof without visible pixels')
            continue
        if not extent or compared!=extent or coverage>compared or status!='identical':
            issues.append('field colour comparison did not cover all seven targets and depth')
            continue
        if auto and not re.fullmatch('[1-9][0-9]*',values.get('passed','')):
            issues.append('missing visible field samples')
            continue
        if requested=='find614' and (values.get('passed')!='614' or values.get('count')!='6144' or
                                     values.get('ps')!='B0CB5EE3' or not auto):
            issues.append('field colour sample does not match the requested 614-sample draw')
            continue
        if shared and (values.get('ready')!=expected_targets or values.get('input')!='03' or values.get('output')!='00'):
            issues.append('shared field inputs or private verification outputs not confirmed')
            continue
        matches+=1
        if sweep and step!='0':
            visible+=1
            hit_614 |= values.get('passed')=='614'
    if sweep and (len(steps)!=13 or not visible or replay):
        issues.append('incomplete field sweep or no visible 6144-index draw')
    if requested and requested not in ('auto','find614','sweep') and requested not in {str(k) for k in proof_draws}:
        issues.append('requested field draw not observed')
    if (rows or requested) and not matches:
        issues.append('no visible matching field draw')
    if sweep and private and zproofs!=len(steps):
        issues.append('missing independent per-draw depth comparison')
    check = dict(verified=matches>0 and not issues, matches=matches, rows=rows, problems=issues)
    if sweep:
        check.update(private_depth=private, depth_probes=zproofs, after_dx12=published,initial_checks=depth_checks)
        check.update(sweep_visible=visible, matched_614=hit_614 and check['verified'])
    return check


def lifecycle(result: dict, text: str) -> bool:
    """An atlas release occurs *after* the per-scene observation, during NEXT.

    Attribute that release to the interval between its map's own preload
    and the next one. An early constructor count can miss the exact (1,1)
    pair when two colour requests finish first. A loaded archive followed
    by an exact count of both arrays for all slots is definitive evidence.
    No other issue can be cleared, and a partial release is always a fault.
    """
    spans = []
    for line in text.splitlines():
        if m := re.search(r'\bSTREAMWORLD map ([\w-]+):', line):
            pool = POOL.search(line)
            spans.append({'map': m[1], 'pool': int(pool[2]) if pool else 0, 'loaded': 0, 'released': []})
        elif spans and 'SWATLAS loaded ' in line:
            spans[-1]['loaded'] += 1
        elif spans and (m := ATLAS_RELEASE.search(line)):
            spans[-1]['released'].append([int(m[1]), int(m[2])])
    result['atlas_lifetimes'] = spans
    problems = []
    targets = result['targets']
    if [s['map'] for s in spans] != [t['map'] for t in targets]:
        problems.append('preload sequence differs from the requested maps')
    for i, obs in enumerate(result['entries']):
        target = obs['target']
        if i >= len(spans) or i >= len(targets) or spans[i]['map'] != target['map']:
            problems.append(f'{i}: no matching preload for observed map')
            continue
        span = spans[i]
        # Keep historical releases reviewable after a pool grows. The
        # plan and actual preload for that launch must agree independently
        # of the slot count in today's installer.
        slots = targets[i].get('pool', 0)
        if target.get('pool', 0) != slots or span['pool'] != slots:
            problems.append(f"{i}: {target['map']} requested {slots} slots, loaded {span['pool']}")
            continue
        meta = target.get('profile')
        if not meta or meta['kind'] == 5:
            if span['loaded'] or span['released']:
                problems.append(f"{i}: unexpected private atlas on {target['map']}")
            continue
        expected = [[slots, slots]]
        if span['loaded'] == 1 and span['released'] == expected:
            if ATLAS_PENDING in obs['problems']:
                obs['problems'].remove(ATLAS_PENDING)
                obs['binding_evidence'] = 'complete release counts'
        elif span['released'] or span['loaded'] != 1 or i + 1 < len(spans):
            problems.append(f"{i}: incomplete shared atlas lifetime on {target['map']}, "
                            f"expected {slots}/{slots}, observed {span['released']}")
    # Old runs may predate capture of the explicit developer switches. Require
    # their own installation records before interpreting native submissions.
    opts={key.strip().lower():value.strip() for entry in result.get('ini',[]) for key,_,value in (entry.partition('='),)}
    interface=opts.get('nativeinterface12')=='1'
    for prefix,key in (('UI12','ui12'),('MESHCOLOR12','mesh_colour')):
        mode = 'native' if interface and prefix=='UI12' else result.get(key+'_mode')
        if not mode and prefix=='UI12':
            marker = re.search(r'\bUI12 installed=\d+ verified=\d+ mode=(native|proof|inspect|survey)',text)
            if marker:
                mode = marker[1]
        if not mode and prefix=='MESHCOLOR12':
            marker = re.search(r'\bMESHCOLOR12 inspect=0 proof=1 publish=([01])(?: joint=([01]))?',text)
            if marker:
                mode = (('joint' if marker[1]=='1' else 'jointproof') if marker[2]=='1'
                        else ('native' if marker[1]=='1' else 'proof'))
        if mode:
            if prefix=='UI12':
                from render_lifetime import by_mission
                check = by_mission(text, lambda part: colour_consumer(part,prefix,mode),
                                   install=r'\bUI12 installed=', activity=r'\bUI12 (?:survey summary|coverage|proof|fullscreen|inspect)')
            else:
                check = colour_consumer(text,prefix,mode)
            result[key] = check
            problems.extend(check['problems'])
    if interface or 'UI12 maskKey ' in text:
        from ui_sample_check import review_mask_keys
        result['ui12_keys']=review_mask_keys(text,result.get('ui12',{}).get('mode') or result.get('ui12_mode',''))
        if interface and not result['ui12_keys']['available']:
            problems.append('missing UI mask key inventory')
        problems.extend(result['ui12_keys']['problems'])
    if interface or result.get('ui12_ms') or 'UI12 MS installed=' in text:
        from ui_sample_check import review as review_ms
        result['ui12_samples']=review_ms(text,result.get('ui12',{}).get('mode') or result.get('ui12_mode',''))
        problems.extend(result['ui12_samples']['problems'])
    hud=opts.get('nativehud12')=='1'
    trails=opts.get('nativetrails12')=='1'
    if (hud or trails) and not interface:
        terminal=re.findall(r'\bUI12 terminal=(\d+) verified=(\d+) hud=(\d+) trails=(\d+)\b',text)
        if terminal!=[('1','1',str(int(hud)),str(int(trails)))]:
            problems.append('missing or invalid UI12 terminal for native HUD or trails')
    mode=result.get('ui12',{}).get('mode') or result.get('ui12_mode') or 'native'
    if hud or result.get('ui12_hud_requested') or 'UI12 hud installed=' in text:
        from hud_pass_check import review as review_hud
        result['ui12_hud']=review_hud(text,'native' if hud else mode,official=hud)
        problems.extend(result['ui12_hud']['problems'])
    if trails or result.get('ui12_trails_requested') or 'UI12 trails installed=' in text:
        from trail_pass_check import review as review_trails
        result['ui12_trails']=review_trails(text,'native' if trails else mode)
        problems.extend('UI12 trails '+problem for problem in result['ui12_trails']['problems'])
    if 'NativeFieldColor12=1' in result.get('ini',[]) or 'FIELDCOLOR12 batchSubmit ' in text:
        check = field_batch_evidence(text)
        result['field_batches'] = check
        problems.extend(check['problems'])
    if result.get('mesh12_mode') or 'MESH12 installed=' in text:
        mesh = mesh_evidence(text,result.get('mesh12_mode',''),result.get('mesh12_clip',''))
        result['mesh12'] = mesh
        problems.extend(mesh['problems'])
    request = result.get('field_compare', '')
    if request or 'FIELDCOLOR12 proof ' in text:
        # The independent copy control leaves both the DSV and texture arrays private.
        # The colour-share environment request is only active on a shared post path.
        shared = result.get('field_share',False) and 'NativePostShared12=0' not in result.get('ini',[])
        check = field_colour(text,request,shared)
        if request=='sweep':
            legacy = int(result.get('field_legacy_span',False))
            if not any('FIELD12 geometry probe installed=1 ' in line and f'legacy={legacy}' in line.split()
                       for line in text.splitlines()):
                check['problems'].append('unconfirmed field submission mode')
                check['verified'] = False
                check['matched_614'] = False
        result['field_colour'] = check
        problems.extend(check['problems'])
    layer,ao=opts.get('nativelayer12')=='1',opts.get('nativeao12')=='1'
    lighting,fxaa=opts.get('nativelighting12')=='1',opts.get('nativefxaa12')=='1'
    sky=opts.get('nativesky12')=='1'
    decal=opts.get('nativedecal12')=='1'
    if layer or ao or lighting or fxaa or sky or decal:
        from native_pass_check import review
        result['native_passes']=review(text,layer=layer,ao=ao,lighting=lighting,fxaa=fxaa,sky=sky,decal=decal)
        problems.extend(result['native_passes']['problems'])
    if opts.get('nativecluster12')=='1':
        from cluster_pass_check import review as review_clusters
        result['cluster12']=review_clusters(text)
        problems.extend(result['cluster12']['problems'])
    if opts.get('nativeleaf12')=='1':
        from native_pass_check import foliage
        result['leaf12']=foliage(text)
        problems.extend(result['leaf12']['problems'])
    materials=[name for name in ('marks','plant') if opts.get('native'+name+'12')=='1']
    if materials:
        from material_pass_check import review as review_materials
        receipt=result['material12']=review_materials(text,materials)
        problems.extend(receipt['problems'])
    compute_mode=result.get('compute12_mode') or ('native' if opts.get('nativecompute12')=='1' else '')
    if compute_mode or 'GPUFX COMPUTE12 ' in text:
        from compute_pass_check import review as review_compute
        result['compute12']=review_compute(text,compute_mode)
        problems.extend(result['compute12']['problems'])
    result['lifecycle_problems'] = problems
    result['ok'] = bool(targets) and not (
        problems or result.get('rc', 1) or result.get('error') or result.get('unrestored', True)
        or result.get('game_running', True) or result.get('placed_files_remaining', True)
        or len(result['entries']) != len(targets) or any(e['problems'] for e in result['entries']))
    return result['ok']


def outfit_stats(rows: list[str]) -> dict:
    """Check the close-up Wing Diver rig without assuming all soldiers share its bone indices."""
    problems = []
    samples, jumps, model, hd = [], [], [], {}
    current = None
    for row in rows:
        if 'SWMODEL player=1 ' in row and 'valid=1' in row:
            model.append(_values(row))
        elif m := re.search(r'HDSTREAM (actor|ground|weapon|facade|other) count=(\d+) dequeued=(\d+) '
                            r'applied=(\d+) take_ms=\d+\.\.\d+ ready_ms=\d+\.\.(\d+)', row):
            hd[m[1]] = dict(count=int(m[2]),applied=int(m[4]),ready_ms=int(m[5]))
        elif 'OUTFIT rebase step=' in row:
            current = []
            jumps.append(current)
        elif current is not None and 'OUTFIT pose step=' in row:
            m = re.search(r'head_gap_m=(\S+)',row)
            if m:
                try:
                    value = float(m[1])
                except ValueError:
                    value = math.nan
                if not math.isfinite(value) or value < 0:
                    problems.append('nonfinite or negative head-to-hair displacement')
                    continue
                current.append((value, 'hold=0 active=1' in row))
                samples.append(value)
    views = [s for s in model if s.get('bones') == 99 and s.get('drawn') and
             s.get('indicesValid') and s.get('indices') in (64074,16866,14874)]
    if samples and any('SWBATTLE departure to ' in r for r in rows):
        if max(samples) > .5:
            problems.append('hair detached after a position jump')
        if not all(v and any(active for _,active in v) for v in jumps):
            problems.append('missing jump sample or no resumption of secondary physics')
    return dict(jumps=len(jumps),samples=len(samples),max_gap_m=max(samples,default=None),
                first_gap_m=[group[0][0] for group in jumps if group],
                close_views=len(views),lods=sorted({s['lod'] for s in views if 'lod' in s}),
                indices=sorted({s['indices'] for s in views}),hd=hd,problems=problems)


def analyze(text: str, target: dict) -> dict:
    """Evaluate runtime evidence against the bound map profile resolved before launch."""
    rows = text.splitlines()
    scene = _scene(rows)
    info = atmosphere_run.summary(scene)
    problems = info['problems']
    problems.extend(r for r in rows if FAULT.search(r))
    name = target['map']
    meta = target.get('profile', {})
    cave = meta.get('kind') == 5
    world = name == 'AF_STREAM_RANGE'
    place = name.startswith('AF_PLACE_')
    markers = sorted({m[1].upper() for row in scene if (m := BEGIN.search(row))})
    if markers != [name]:
        problems.append(f'expected {name}, observed {markers or "no map marker"}')
    observed = [m[1] for row in scene if (m := LIVE.search(row))]
    pools = [dict(map=m[1], size=int(m[2]), ring=int(m[3])) for row in scene if (m := POOL.search(row))]
    footprints = [dict(map=m[1], kind=int(m[2]), full=int(m[3]), bounds=[float(v) for v in m[4].split(',')],
                       cols=int(m[5]), rows=int(m[6]), mask_size=int(m[7]))
                  for row in scene if (m := FOOTPRINT.search(row))]
    rays = [dict(x=float(m[1]), z=float(m[2]), y=float(m[3]), pool=m[4] == 'a pool block',
                 sample=float(m[5]), surface=float(m[6]), delta=float(m[8]), feet=float(m[9]))
            for row in scene if (m := RAY.search(row))]
    props = [row for row in scene if 'SWPROP table ' in row or 'SWPROP district ' in row]
    prop_blocks = [_values(row) for row in scene if 'SWPROP ready block=' in row]
    prop_stats = [_values(row) for row in scene if 'SWPROP summary blocks ' in row]
    atlas = [row for row in scene if 'SWATLAS ' in row]
    tiles = [_values(row) for row in scene if 'WIND tiles ' in row]
    ground = [_values(row) for row in scene if 'WIND ground ' in row]
    terrain = [row for row in scene if 'TERRAINDIG map ' in row]
    buildings = [row for row in scene if 'AIR buildings:' in row]
    rings = [int(m[1]) for row in scene if (m := re.search(r'STREAMWORLD the ring filled: (\d+) blocks live', row))]
    stats = [row for row in scene if 'STREAMWORLD status:' in row]
    info.update(markers=markers, live=observed, pools=pools, footprints=footprints, atlas=atlas, rays=rays,
                props=props, prop_blocks=prop_blocks, prop_stats=prop_stats, buildings=buildings, tiles=tiles,
                ground=ground, terrain=terrain,
                rings=rings, status=stats)
    if not any(f'TERRAINDIG map {name}:' in row for row in terrain):
        problems.append('terrain system did not load the expected map')
    if cave:
        if not any(f'STREAMWORLD underground {name}: original cave collision' in row for row in scene):
            problems.append('missing independent cave handling')
        if observed or pools or footprints or any('first streaming FMEX' in row for row in atlas):
            problems.append('surface streaming unexpectedly active inside cave')
    else:
        if not pools or any(p['map'] != name or p['size'] != target['pool'] or p['ring'] != target['ring'] for p in pools):
            problems.append('missing or mismatched pool')
        if name not in observed or any(n != name for n in observed):
            problems.append('expected streaming terrain did not enter live state')
        if not rings or min(rings) < 1:
            problems.append('no completed streaming ring')
        if not stats or not rays:
            problems.append('missing player collision status or finite hit')
        if any(' unresolved at ' in row for row in scene if 'STREAMWORLD slot ' in row):
            problems.append('unresolved pool slot')
        for r in rays:
            if r['pool'] and abs(r['delta']) > .12:
                problems.append('collision diverges from sampled stream surface')
            if r['pool'] and r['y'] < r['feet'] - 500:
                problems.append('player ray hit a buried streaming layer')
        if not world and not place:
            if not footprints:
                problems.append('no bound terrain profile')
            for f in footprints:
                if (f['map'] != name or f['full'] != int(meta['streamed_core']) or
                    any(f[k] != meta[k] for k in ('kind', 'cols', 'rows', 'mask_size')) or
                    len(f['bounds']) != 4 or any(abs(v - t) > .06 for v, t in zip(f['bounds'], meta['bounds']))):
                    problems.append('runtime footprint disagrees with the installed profile')
            if not any('SWATLAS first streaming FMEX bound both private arrays' in row for row in atlas):
                problems.append(ATLAS_PENDING)
            if not any(f'SWPROP table {name} ' in row and 'on=1' in row for row in props):
                problems.append('no active shared surface object table')
            if not meta['streamed_core'] and rays and all(r['pool'] for r in rays):
                problems.append('no native hit at the original mission spawn')
        if place:
            place_rows = [row for row in rows if 'STREAMWORLD place ' in row and 'heights and cover read in' in row]
            info['place_data'] = place_rows
            if not place_rows or not any('a real place on site ' in row for row in scene):
                problems.append('real height and cover layers were not loaded')
        if not any(t.get('active') and t.get('regions') and t.get('surveyed') for t in tiles):
            problems.append('no active surveyed wind tiles')
    fields = info['air']
    if len({c.get('serial') for c in fields}) < 2 or not any(c['surveyed'] and c['total'] == c['nx'] * c['nz'] for c in fields):
        problems.append('incomplete terrain or no evolving wind field')
    if any(c.get('failures', 1) or c.get('lost') or c['flowing'] > c['open'] or c['open'] > c['ports'] for c in fields):
        problems.append('wind solver errors, source losses or inconsistent openings')
    if meta.get('kind') == 1 and not buildings:
        problems.append('no building airflow index for the city')
    info['outfit'] = outfit_stats(scene)
    problems.extend(info['outfit']['problems'])
    info['problems'] = list(dict.fromkeys(problems))
    return info


def seam_floor_stats(lines: list[str], shots: dict, errors: list[str]) -> dict:
    """A single blast across the boundary indexes one event in both sectors."""
    rows = [(line.split('SWSEAM ', 1)[1].split()[0], _values(line)) for line in lines if 'SWSEAM ' in line]
    evidence = {phase: [row for name, row in rows if name == phase] for phase in ('before', 'settled', 'return')}
    if (_values(lines[0]).get('seam') != 1 or len(shots.get('settled', [])) != 2 or
            [name for name, _ in rows] != ['before', 'before', 'settled', 'settled', 'return', 'return']):
        errors.append('incomplete cross-tile shot trace')
        return evidence
    digs = [_values(line) for line in lines if 'SWDIG seq=' in line]
    for index in range(2):
        start, cut, end = [evidence[k][index] for k in ('before', 'settled', 'return')]
        seq = shots['settled'][index].get('seq')
        owners = [row for row in digs if row.get('seq') == seq]
        if (not seq or len(owners) != 1 or owners[0].get('blast') != 1 or
                any(r.get('events') != 1 or r.get('seq') != seq for r in (cut, end))):
            errors.append(f'crater {index} does not have exactly one native event shared across the seam')
        if (start.get('primary') != 1-index or start.get('reserve') != 1 or
                abs(abs(start.get('lift', 0))-250.003815) > .002 or cut.get('cut', 0) <= .1 or
                start.get('west_body') != end.get('old') or end.get('new') in (None, end.get('old'), 0xFFFFFFFF) or
                any(r.get('index') != index or r.get('pool') != 1 or not 0 <= r.get('gap', -1) <= .02
                    for r in (start, cut, end))):
            errors.append(f'neighbour {index} lost its native height or re-entry identity')
    return evidence


def projectile_floor_stats(lines: list[str], errors: list[str]) -> dict:
    """Separate native sweep, gap recovery, cold-state replay and on-foot return."""
    settings = _values(lines[0]) if lines else {}
    rows = [(line.split('SWPAIR ', 1)[1].split()[0], _values(line)) for line in lines if 'SWPAIR ' in line]
    phases = ('armed', 'fired', 'path', 'takeover', 'settled', 'unloaded', 'return', 'done')
    data = {key: [value for name, value in rows if name == key] for key in phases}
    if (settings.get('projectiles') != 1 or settings.get('hit') != 0 or settings.get('engage') != 0 or
            any(len(data[key]) != count for key, count in [('armed', 1), ('fired', 2), ('takeover', 1),
                                                           ('settled', 2), ('unloaded', 1), ('return', 2), ('done', 1)])):
        errors.append('missing the two native projectiles or their complete delivery history')
        return data
    order = [name for name, _ in rows if name != 'path']
    if order != ['armed', 'fired', 'fired', 'takeover', 'settled', 'settled', 'unloaded', 'return', 'return', 'done']:
        errors.append('the two shots did not pass through the intended lifecycle')
    armed, capture, done = data['armed'][0], data['takeover'][0], data['done'][0]
    if (armed.get('slots', 0) < 1 or armed.get('empty') != 2 or capture.get('index') != 1 or
            capture.get('queued') != 1 or capture.get('live') != 0 or capture.get('due') != 0 or
            capture.get('captures') != 1 or data['unloaded'][0].get('count') != 2 or
            (done.get('shots'), done.get('native'), done.get('recovered'), done.get('reentered')) != (2, 1, 1, 2)):
        errors.append('native and missing-tile ownership did not remain exclusive')
    for i in range(2):
        fire, result, visit = [data[key][i] for key in ('fired', 'settled', 'return')]
        seen = [r for r in data['path'] if r.get('index') == i and r.get('live') == 1-i]
        if (not seen or fire.get('owner') != 1 or fire.get('live') != 1-i or fire.get('radius', 0) < 3 or
                any(row.get('index') != i for row in (fire, result, visit)) or result.get('captures') != i or
                result.get('events') != 1 or visit.get('events') != 1 or not result.get('seq') or
                result.get('seq') != visit.get('seq') or result.get('before', 0)-result.get('after', 0) <= .1):
            errors.append(f'projectile {i} lost its native identity or crater was not delivered once')
        if (visit.get('pool') != 1 or visit.get('support') != 1 or visit.get('away', 10) >= 6 or
                visit.get('epoch', 0) <= armed.get('epoch', 0) or not {'ray', 'surface', 'expected'} <= visit.keys() or
                abs(visit['ray']-visit['expected']) >= .02 or abs(visit['surface']-visit['expected']) >= .0001 or
                abs(visit['expected']-result.get('after', 0)) > .0001):
            errors.append(f'projectile {i} has no persistent crater beneath the returning player')
    if data['settled'][0].get('seq') == data['settled'][1].get('seq'):
        errors.append('the two projectile events have the same sequence')
    return data


def pressure_floor_stats(lines: list[str], errors: list[str]) -> dict:
    """Stress the fallback path with synthetic occupancy and real native floors."""
    settings = _values(lines[0]) if lines else {}
    phases = ('start', 'ready', 'shifted', 'promoted', 'drained', 'returned', 'done')
    rows = [(line.split('SWPRESSURE ', 1)[1].split()[0], _values(line)) for line in lines if 'SWPRESSURE ' in line]
    if (settings.get('pressure') != 1 or settings.get('reserve') != 0 or settings.get('hit') != 0 or
            tuple(phase for phase, _ in rows) != phases):
        errors.append('incomplete primary floor exhaustion or re-entry test')
        return {}
    result = dict(rows)
    start, ready, shifted, promoted, drained, returned, done = [row for _, row in rows]
    size = start.get('synthetic', 0)
    if (size != 160 or start.get('primary', 0) != start.get('held') or not 0 < start.get('held', 0) < size or
            start.get('unmet') != size or ready.get('verified') != size or shifted.get('verified') != size or
            shifted.get('epoch', 0) <= start.get('epoch', 0) or shifted.get('edited') != 2):
        errors.append('missing complete overflow coverage, an edit or a real origin shift')
    if any(not 0 <= row.get('gap', -1) <= .02 for row in (ready, shifted, promoted, returned)):
        errors.append('one or more overflow rays missed the expected terrain')
    if (ready.get('first') == ready.get('second') or
            any(old_id != row.get('old') or row.get('new') in (None, old_id)
                for old_id, row in ((ready.get('first'), promoted), (ready.get('second'), returned))) or
            drained.get('retired') != size or drained.get('remaining') != 0 or returned.get('edit_retained') != 1 or
            done.get('remaining') != 0 or done.get('retired') != size+1):
        errors.append('primary handback, collision retirement or re-entry identity failed')
    return result


def reserve_floor_stats(lines: list[str], errors: list[str]) -> dict:
    """Both extra height fields keep their native identities until retirement."""
    settings = _values(lines[0]) if lines else {}
    made = [_values(line) for line in lines if 'SWRESERVE made ' in line]
    ready = [_values(line) for line in lines if 'SWRESERVE ready ' in line]
    shifted = [_values(line) for line in lines if 'SWRESERVE shifted ' in line]
    done = [_values(line) for line in lines if 'SWRESERVE done ' in line]
    if (settings.get('reserve') != 1 or settings.get('hit') != 0 or
            len(made) != 2 or len(ready) != 1 or len(shifted) != 1 or len(done) != 1):
        errors.append('incomplete independent terrain-body lifecycle')
    else:
        pair = [body.get('body') for body in made]
        if (len(set(pair)) != 2 or any(b.get('body') == b.get('source') or b.get('distinct') != 1 or
                b.get('filter', 0) & 31 != 17 or not 0 <= b.get('material', -1) < 65535 or
                not 0 <= b.get('quality', -1) < 255 for b in made)):
            errors.append('independent floor shape, filter, material or generation could not be verified')
        if any([sample.get('first'), sample.get('second')] != pair for sample in ready + shifted + done):
            errors.append('support body identity changed')
        if (shifted[0].get('epoch', 0) <= ready[0].get('epoch', 0) or done[0].get('retired') != 2 or
                any(not 0 <= sample.get(k, -1) <= .02 for k in ('gap_a', 'gap_b') for sample in ready + shifted)):
            errors.append('support body ray, origin shift or release failed')
    return dict(made=made, ready=ready, shifted=shifted, released=done)


def battle_route(lines: list[str], distance: int, requested: int, return_trip: bool, errors: list[str]) -> dict:
    """Check a signed world-space route and the actual points on each leg."""
    cfg = _values(lines[0])
    radians = math.radians(requested)
    dx, dz = math.cos(radians), math.sin(radians)
    if (not 0 <= requested < 360 or cfg.get('angle') != requested or cfg.get('dist') != distance or
            cfg.get('return') != int(return_trip) or not {'x', 'z', 'dir_x', 'dir_z'} <= cfg.keys() or
            abs(cfg['dir_x']-dx) > 1e-7 or abs(cfg['dir_z']-dz) > 1e-7 or
            distance*max(abs(dx), abs(dz)) > 516000.0001 or
            not 0 < cfg.get('speed', 0)*max(abs(dx), abs(dz)) <= 8000.001):
        errors.append('missing or inconsistent requested battle heading, distance or speed')
        return {}
    turns = [i for i, line in enumerate(lines) if 'SWRETURN start ' in line]
    endings = [i for i, line in enumerate(lines) if 'SWRETURN done ' in line]
    if len(turns) != int(return_trip) or len(endings) != int(return_trip) or (turns and turns[0] >= endings[0]):
        errors.append('missing or unexpected return leg')
        return {}
    start_x, start_z = cfg['x'], cfg['z']
    split = turns[0] if turns else len(lines)
    roster = [_values(line) for line in lines if 'SWBACK s=' in line]
    if return_trip and (not roster or any(not row.get('original') or row.get('outside') != 0 for row in roster) or
            any(row['original'] > prev['original'] or row.get('retained', 0) < row['original']
                for prev, row in zip(roster, roster[1:]))):
        errors.append('return trip lost original squad continuity or reacquired a replacement')

    def leg(section: list[str], ux: float, uz: float, length: float, home: bool) -> dict:
        rows = [_values(line) for line in section if 'SWLINE t=' in line]
        control = motion = radius = axial = 0.
        previous = length if home else 0.
        for row in rows:
            if not {'s','x','z','put_x','put_z'} <= row.keys():
                errors.append('incomplete position on the battle route')
                break
            s = row['s']
            if not 0 <= s <= length+.06 or (previous-s if home else s-previous) < -.06:
                errors.append('non-monotonic battle route')
                break
            previous = s
            x, z = row['x']-start_x, row['z']-start_z
            radius = max(radius, math.hypot(x,z))
            axial = max(axial, abs(x), abs(z))
            # s is rounded to decimetres, put_x/z to millimetres.
            control = max(control, abs(row['put_x']-start_x-ux*s), abs(row['put_z']-start_z-uz*s))
            if s != (0 if home else distance):
                motion = max(motion, abs(row['x']-row['put_x']), abs(row['z']-row['put_z']))
        if (not rows or control > .06 or motion > .025 or radius < length-8192 or
                (home and previous != 0) or (not home and previous < length-1024)):
            errors.append('actual battle flight did not follow the signed route')
        return dict(samples=len(rows), control_error=round(control, 4), flight_error=round(motion, 4),
                    max_radial_metres=round(radius, 3), max_axis_metres=round(axial, 3))

    report = dict(angle=requested, outbound=leg(lines[:split], dx, dz, distance, False))
    if return_trip:
        turn = _values(lines[split])
        final = _values(lines[endings[0]])
        if not {'x','z','length','dir_x','dir_z','speed','epoch'} <= turn.keys() or not {
                'x','z','origin_x','origin_z','epoch','gap'} <= final.keys():
            errors.append('incomplete native return endpoints')
            return report
        length = turn['length']
        back = lines[split+1:endings[0]]
        if (abs(length-distance) >= 1024 or abs(math.hypot(turn['x']-start_x,turn['z']-start_z)-length) > .003 or
                abs(start_x+length*turn['dir_x']-turn['x']) > .003 or
                abs(start_z+length*turn['dir_z']-turn['z']) > .003 or
                not 0 < turn['speed']*max(abs(turn['dir_x']),abs(turn['dir_z'])) <= 8000.001):
            errors.append('return trip did not start at the actual landing')
        report['inbound'] = leg(back, turn['dir_x'], turn['dir_z'], length, True)
        land = [_values(line) for line in back if 'SWLAND raw=' in line]
        rear = [_values(line) for line in back if 'SWBACK s=' in line]
        home = [r for r in rear if r.get('s') == 0 and r.get('original', 0) > 0 and r.get('retained') and
                r.get('supported') == r.get('friends', 0)+r.get('foes', 0) and r.get('tiles') and
                r.get('rays') == r.get('tiles') and r.get('outside') == 0 and r.get('low', -100) > -50]
        changes = [_values(line) for line in back if 'SWORIGIN epoch=' in line]
        gap = math.hypot(final['x']-start_x,final['z']-start_z)
        if (not changes or final['epoch'] <= turn['epoch'] or final['epoch'] != changes[-1].get('epoch') or
                not any('SWLINE landed ground=1' in line for line in back) or len(land) != 1 or
                land[0].get('raw') != 1 or land[0].get('pool') != 1 or land[0].get('stable_ms', 0) < 80 or
                abs(land[0].get('gap', 100)) > .15 or len(home) < 4 or gap > 10 or abs(gap-final['gap']) > .003 or
                max(abs(final['x']-final['origin_x']),abs(final['z']-final['origin_z'])) > 1.5*cfg.get('shiftat', 0)+1024):
            errors.append('no grounded return to the original squad with a local origin')
        report['home'] = dict(landing=land, shifts=len(changes), grounded_samples=len(home),
                              original=home[-1]['original'] if home else 0, metres=round(gap, 3))
    return report


def passive_engagement(lines: list[str], distance: int, errors: list[str]) -> dict:
    """Check the original squad and enemy HP trace during the player's absence."""
    settings = _values(lines[0]) if lines else {}
    if settings.get('engage') != 1 or settings.get('hit') != 0 or any(
            marker in line for marker in ('SWBACK hit ', 'SWWIN hit ', 'SWBACK no contact') for line in lines):
        errors.append('passive engagement needs disabled test damage throughout')
    threshold = 300000 if distance >= 320000 else 145000
    previous = {}
    shot_times, hit_times, observed = [], [], []
    onsite_shots, onsite_hits = [], []
    fired = player = hurt = loss = time = 0
    onsite_fired = onsite_hurt = onsite_loss = 0
    at_destination = False
    for line in lines:
        if 'SWLINE t=' in line:
            sample = _values(line)
            time = sample.get('t', 0)
            travelled = math.hypot(sample.get('x',0)-settings.get('x',0),sample.get('z',0)-settings.get('z',0))
            if sample.get('s') == distance and travelled > distance-1024 and sample.get('pool'):
                observed.append(time)
        elif 'SWBACK s=' in line:
            previous = _values(line)
            # Keep flight and endpoint evidence separate. A 480 km
            # traverse can already have an encounter at the 300 km gate.
            at_destination = previous.get('s') == distance and previous.get('nearest', 0) >= distance-1000
            if previous.get('nearest', 0) <= threshold or not previous.get('original'):
                continue
            changes = previous.get('enemy_hurt', 0)
            value = previous.get('enemy_loss', 0)
            if 0 < changes <= previous.get('retained', 0) and 0 < value <= previous.get('loss', 0)+.001:
                hit_times.append(time)
                hurt += changes
                loss += value
                if at_destination:
                    onsite_hits.append(time)
                    onsite_hurt += changes
                    onsite_loss += value
        elif 'PERFCOMBAT frames=' in line:
            sample = _values(line)
            player += sample.get('rounds_player', 0)
            if (previous.get('nearest', 0) > threshold and previous.get('original') and
                    previous.get('friends', 0) == sample.get('friends') and sample.get('friends', 0) > 0 and
                    sample.get('rounds_squad', 0) > 0 and sample.get('rounds_player') == 0):
                shot_times.append(time)
                fired += sample['rounds_squad']
                if at_destination and observed and time-observed[0] >= .5:
                    onsite_shots.append(time)
                    onsite_fired += sample['rounds_squad']
    # The combat counter covers the preceding half-second. The shots may
    # precede a change in HP by their travel time and one sample interval.
    overlap = sum(any(-.75 <= hit-fired_at <= 3.0 for fired_at in shot_times) for hit in hit_times)
    onsite_overlap = sum(any(-.75 <= hit-fired_at <= 3.0 for fired_at in onsite_shots) for hit in onsite_hits)
    if distance >= 500000 and (not onsite_fired or not onsite_hurt or not onsite_overlap):
        errors.append('missing concurrent squad fire and enemy HP loss after reaching the destination')
    span = observed[-1]-observed[0] if observed else 0
    landing = next((_values(line) for line in lines if 'SWLAND raw=' in line), {})
    if (landing or settings.get('landing_v', 0) >= 2) and (landing.get('raw') != 1 or landing.get('pool') != 1 or
            landing.get('stable_ms', 0) < 80 or abs(landing.get('gap', 10.)) > .15):
        errors.append('missing stable native landing contact with the active terrain')
    if span < 48 or len(observed) < 100:
        errors.append('missing full passive observation at the destination')
    if player or not fired or not hurt or not overlap:
        errors.append(f'no concurrent rear squad fire and enemy HP loss beyond {threshold//1000} km without player fire')
    return dict(observed_s=round(span, 2), samples=len(observed), minimum_distance=threshold, landing=landing,
                destination=dict(minimum_distance=distance-1000, squad_rounds=onsite_fired,
                                 enemy_changes=onsite_hurt, enemy_loss=round(onsite_loss, 3), overlapping_samples=onsite_overlap),
                squad_rounds=fired, player_rounds=player,
                enemy_damage_samples=len(hit_times), enemy_changes=hurt, enemy_loss=round(loss, 3), overlapping_samples=overlap)


def round_sync_stats(lines: list[str], distance: int, errors: list[str]) -> dict:
    """Prove a single real round survived a one-block observation shift."""
    cfg = _values(lines[0])
    plans = [(i,_values(line)) for i,line in enumerate(lines) if 'SWROUND planned ' in line]
    applied = [(i,_values(line)) for i,line in enumerate(lines) if 'SWROUND applied ' in line]
    resumed = [_values(line) for line in lines if 'SWROUND resumed ' in line]
    report = dict(planned=[row for _,row in plans], applied=[row for _,row in applied], resumed=resumed, verified=0)
    observe = [i for i,line in enumerate(lines) if 'SWBACK observe ms=50000 hit=0 home=0' in line]
    land = [i for i,line in enumerate(lines) if 'SWLAND raw=' in line]
    if (cfg.get('roundsync') != 1 or cfg.get('engage') != 1 or cfg.get('return') != 1 or cfg.get('hit') != 0 or
            len(observe) != 1 or len(land) != 1 or not 1 <= len(plans) == len(applied) <= 8):
        errors.append('missing synchronized natural fire inside the observation interval')
        return report
    previous = observe[0]
    restarted = 0
    for attempt, ((i,first),(j,last)) in enumerate(zip(plans,applied),1):
        epoch = first.get('epoch')
        def marker(name):
            matches = [(index,_values(line)) for index,line in enumerate(lines)
                       if name in line and _values(line).get('epoch') == epoch]
            return matches[0] if len(matches)==1 else (-1,{})
        forecast, flight = marker('SWFLIGHT epoch=')
        finish, moved = marker('SWORIGIN epoch=')
        precise, precision = marker('SWPRECISION epoch=')
        delta = re.search(r'from=\(([-\d.]+),([-\d.]+)\) to=\(([-\d.]+),([-\d.]+)\)', lines[finish]) if finish>=0 else None
        if (not delta or not previous < forecast < i < j < precise < finish < land[0] or
                first.get('attempt') != attempt or last.get('attempt') != attempt or last.get('epoch') != epoch or
                not 500 <= first.get('elapsed_ms',0) < 47500 or
                not first['elapsed_ms'] <= last.get('elapsed_ms',0) < 50000 or
                first.get('separation',0) < distance-1000 or first.get('damage',0) <= 0 or first.get('speed',0) <= 1 or
                not 0 <= first.get('age',-1) < first.get('life',0)-1 or
                not 0 < flight.get('inside', 0) <= flight.get('seen', 0) or flight.get('margin',-1) < 0 or
                precision.get('moved') != 1 or not precision.get('measured') or precision.get('lost') != 0):
            errors.append('synchronized rebase lacks a complete ordered forecast and physical shift')
            continue
        before_x, before_z, after_x, after_z = map(float,delta.groups())
        if sorted([abs(before_x-after_x),abs(before_z-after_z)]) != [0.,1024.]:
            errors.append('synchronized rebase did not use one whole terrain block')
        previous = finish
        # Retain a failed attempt if the projectile naturally expired
        # before the following tick. A different shot cannot replace it.
        if last.get('crossed') == 0:
            continue
        if (last.get('crossed') != 1 or last.get('same') != 1 or last.get('life') != first['life'] or
                not first['age'] < last.get('age',-1) < first['life'] or last.get('travelled',0) <= .01 or
                last.get('damage',0) <= 0 or last.get('speed',0) <= 1 or
                not 0 <= last.get('projection_mm',-1) <= 7.813 or not moved.get('flight_checked') or
                moved.get('flight_out') != 0):
            errors.append('the same moving projectile was not verified across the synchronized rebase')
            continue
        k, post = marker('SWROUND resumed ')
        if (not finish < k < land[0] or post.get('attempt') != attempt or
                not last['elapsed_ms'] < post.get('elapsed_ms',0) < 50000):
            errors.append('missing the next native projectile step in the new origin')
            continue
        previous = k
        restarted += 1
        if post.get('verified') == 0:
            continue
        if (post.get('verified') != 1 or post.get('same') != 1 or post.get('life') != first['life'] or
                not last['age'] < post.get('age',-1) < first['life'] or post.get('travelled',0) <= .01 or
                post.get('damage',0) <= 0 or post.get('speed',0) <= 1 or attempt != len(plans)):
            errors.append('no continued native flight after the synchronized rebase')
            continue
        report['verified'] += 1
    if report['verified'] != 1 or restarted != len(resumed):
        errors.append('no verified live round across the synchronized rebase')
    return report


def crossing_stats(text: str, require_tank: bool, distance: int = 54000, battle_hit: bool = False,
                   battle_engagement: bool = False, reserve_floor: bool = False, pressure_floor: bool = False,
                   floor_projectiles: bool = False, floor_seam: bool = False,
                   battle_angle: int = 0, battle_return: bool = False, battle_round_sync: bool = False) -> dict:
    """Use a hit on the actual ground, not a count of live blocks elsewhere."""
    end = re.search(r'SWRUN straight done flown=([\d.]+) shifts=(\d+) epoch=(\d+) samples=(\d+)', text)
    start = text.find('SWRUN straight start')
    if start < 0 or not end or end.start() <= start:
        raise ValueError('missing a complete crossing')
    lines = text[start:end.start()].splitlines()
    rows = [_values(line) for line in lines if 'SWLINE t=' in line]
    settings = _values(lines[0])
    turn = next((i for i, line in enumerate(lines) if 'SWRETURN start ' in line), len(lines))
    errors = []
    if float(end[1]) < distance or not int(end[2]) or len(rows) + 1 != int(end[4]):
        errors.append('incomplete traversal, epoch or ground sample history')
    missing = 0
    largest = 0.
    hits = 0
    epochs = set()
    displacement = flight = drift = 0.
    for row in rows:
        if not {'x','z','put_x','put_z','epoch','ray','surf','pool','live'} <= row.keys() or not row['live']:
            missing += 1
            continue
        epochs.add(row['epoch'])
        offset = max(abs(row['x']-row['put_x']), abs(row['z']-row['put_z']))
        displacement = max(displacement, offset)
        if battle_engagement and (row.get('s') == distance or (battle_return and row.get('s') == 0)):
            drift = max(drift, offset)
        else:
            flight = max(flight, offset)
        if row['pool']:
            hits += 1
            largest = max(largest,abs(row['ray']-row['surf']))
        elif row['ray'] < row['surf'] - 1.:
            # A real tree, building, bridge or preserved core can sit above
            # the bed. A hit on a parked layer cannot count as this floor.
            missing += 1
    if distance > 90112 and not any(row.get('pool') and max(abs(row.get('x', 0)), abs(row.get('z', 0))) > 90112
                                    and 'ray' in row and 'surf' in row and abs(row['ray'] - row['surf']) <= .12 for row in rows):
        errors.append('no verified collision on the global terrain beyond the regional blend')
    if missing or not hits or largest > .12:
        errors.append('gap or height disagreement on the streamed flight path')
    if len(epochs) < 2 or int(end[3]) not in epochs:
        errors.append('origin change not present in flight samples')
    if 'SWLINE landed ground=1' not in text[start:end.start()]:
        errors.append('no supported landing')
    if require_tank and 'SWLINE tank there=1' not in text[start:end.start()]:
        errors.append('departure vehicle missing after rebase')
    rear = {}
    if distance >= 180000:
        changes = [_values(line) for line in lines if 'BIGWORLD battle grown' in line]
        native = [_values(line) for line in lines if 'SWBACK s=' in line]
        shifts = [_values(line) for line in lines if 'SWORIGIN epoch=' in line]
        # Compare like with like. The observer may slide on a steep hill
        # after landing, independently of the instantaneous world rebase.
        jump, point_deltas = [], []
        origin = (0., 0.)
        for line in lines:
            if 'SWORIGIN epoch=' in line:
                target = re.search(r'to=\(([-0-9.]+),([-0-9.]+)\)', line)
                if target:
                    origin = (float(target[1]), float(target[2]))
                pose = re.search(r'player=\(([^)]+)\) now=\(([^)]+)\)', line)
                if pose:
                    before, after = [list(map(float, xyz.split(','))) for xyz in pose.groups()]
                    jump.append(max(abs(a-b) for a, b in zip(before, after)))
            if 'SWPOINT entry=' in line:
                point = _values(line)
                if not {'world_x', 'world_z', 'local_x', 'local_z'} <= point.keys():
                    errors.append('incomplete mission point after rebase')
                else:
                    point_deltas.append(max(abs(point['world_' + k] - point['local_' + k] - o)
                                            for k, o in zip(('x', 'z'), origin)))
        if any(not (v <= .01) for v in jump):
            errors.append('a rebase changed the player world position')
        if any(not (v <= .01) for v in point_deltas):
            errors.append('a script point was placed in the wrong origin')
        far = [r for r in native if r.get('separation', 0) > 131072 and r.get('half', 0) > 65636]
        simultaneous = [r for r in far if r.get('retained') and r.get('original') and
                        r.get('supported') == r.get('friends', 0) + r.get('foes', 0)]
        ungrounded = [r for r in far if not r.get('tiles') or r.get('rays') != r.get('tiles') or
                      r.get('outside') != 0 or r.get('low', -100) < -50]
        extended = distance >= 320000
        maximum = 262144 if extended else 131072
        precision = [_values(line) for line in lines if 'SWPRECISION epoch=' in line]
        if extended:
            moving = [p for p in precision if p.get('moved') == 1]
            if (not any(row.get('half', 0) > 131072 for row in changes) or not moving or
                    not any(r.get('nearest', 0) > 300000 and r.get('original') for r in simultaneous) or
                    any(p.get('measured', 0) <= 0 or p.get('lost') != 0 or p.get('second_out') != 0 or
                        not 0 <= p.get('native_mm', -1) < .01 or not 0 <= p.get('projection_mm', -1) <= 7.813
                        for p in moving)):
                errors.append('extended rebase lacked verified body continuity, coverage or precision')
        if not changes or any(row.get('worlds') != 2 or not 65636 < row.get('half', 0) < maximum or
                              row.get('half') != row.get('edge', 0) + 100 or
                              row.get('half') != row.get('blocks', 0)*1024 + 100 for row in changes):
            errors.append('missing verified in-place battle growth')
        if len(shifts) != int(end[2]) or any(s.get('out') != 0 or s.get('unresolved') != 0 for s in shifts):
            errors.append('a rebase missed its physics bounds check')
        if ungrounded:
            errors.append('a rear tile lost its collision or a rear actor left the world')
        if len(simultaneous) < 4 or not any(r.get('s', 0) > distance-1024 for r in simultaneous):
            errors.append('no sustained original-sector residency beyond the old physics width')
        if not any(r.get('pool') and r.get('s', 0) > distance-1024 for r in rows):
            errors.append('no pool collision at the end of the battle crossing')
        hit = [_values(line) for line in lines if 'SWBACK hit ' in line]
        if battle_hit:
            if len(hit) != 1 or 'body' not in hit[0] or hit[0].get('separation', 0) <= (300000 if extended else 145000) or hit[0].get('same') != 1 or not (
                    0 < hit[0].get('after', 0) < hit[0].get('before', 0)):
                errors.append('native rear damage not observed on the same living actor')
        elif hit:
            errors.append('unexpected damage injection in passive test')
        rear = dict(growth=changes, precision=precision, samples=len(native), distant=len(far), supported=len(simultaneous),
                    checked_origin_positions=len(jump), max_origin_jump=round(max(jump), 5) if jump else None,
                    checked_script_points=len(point_deltas), max_script_offset_error=round(max(point_deltas), 5) if point_deltas else None,
                    collision_failures=len(ungrounded), tile_hits=sum(r.get('rays', 0) for r in far),
                    min_ground_gap=min((r.get('low', 0) for r in far), default=None),
                    max_ground_gap=max((r.get('high', 0) for r in far), default=None),
                    max_separation=max((r.get('separation', 0) for r in native), default=0),
                    moving=sum(r.get('moving', 0) for r in far), damaged=sum(r.get('damaged', 0) for r in far),
                    original=max((r.get('original', 0) for r in far), default=0), test_damage=hit)
        if distance >= 500000 or battle_angle or battle_return or 'angle' in settings:
            rear['route'] = battle_route(lines, distance, battle_angle, battle_return, errors)
            sweeps = [_values(line) for line in lines if 'SWFLIGHT epoch=' in line]
            translated = sum(row.get('flight_checked',0) for row in shifts)
            if (any(p.get('margin', -1) < 0 or not 0 <= p.get('inside', -1) <= p.get('seen', -1) or
                    p.get('epoch') not in {row.get('epoch') for row in shifts} for p in sweeps) or
                    any(row.get('flight_out') != 0 or not 0 <= row.get('flight_mm', -1) <= 7.813 or
                        not 0 <= row.get('flight_checked', -1) <= row.get('rounds', -1) for row in shifts)):
                errors.append('a rebase left an active projectile uncovered or exceeded its projection tolerance')
            if battle_return and (not translated or not any(p.get('inside') for p in sweeps)):
                errors.append('return test did not observe active rounds across a rebase')
            edges = [_values(line) for line in lines if 'SWEDGE epoch=' in line]
            axis = distance*max(abs(math.cos(math.radians(battle_angle))),abs(math.sin(math.radians(battle_angle))))
            if axis > 2*(261220-4096) and not edges:
                errors.append('no precise boundary check beyond the conservative actor span')
            edge_epochs = set()
            for e in edges:
                epoch = e.get('epoch')
                rooms = [e.get(k,-1) for k in ('anchor_room','body_room','flight_room','protected')]
                if (not epoch or epoch in edge_epochs or epoch not in {m.get('epoch') for m in shifts}
                        or e.get('worlds') != 2 or min(e.get(k,0) for k in ('roots','moving','added')) <= 0
                        or min(e.get(k,-1) for k in ('held','spare','groups','fixed','shots')) < 0
                        or e['moving']+e['groups']+e['fixed'] > e['added'] or not all(2048 <= r <= 261220 for r in rooms)
                        or abs(min(rooms[:3])-rooms[3]) > .001
                        or not any(f.get('epoch') == epoch and f.get('seen') == e['shots'] for f in sweeps)):
                    errors.append('incomplete body census or invalid terrain, body or projectile clearance')
                edge_epochs.add(epoch)
            if edges:
                rear['boundary'] = dict(records=edges, minimum_m=min(r.get('protected',-1) for r in edges))
            rear['flights'] = dict(forecasts=sweeps, checked=translated,
                                   maximum_error_mm=max((row.get('flight_mm',0) for row in shifts),default=None))
    if battle_engagement:
        if battle_hit or distance < 180000:
            errors.append('invalid passive battle settings')
        rear['engagement'] = passive_engagement(lines[:turn], distance, errors)
        if any('SWBACK hit ' in line or 'SWWIN hit ' in line or
               ('PERFCOMBAT frames=' in line and _values(line).get('rounds_player', 0)) for line in lines[turn:]):
            errors.append('manual fire or damage injection during passive return')
    if battle_round_sync:
        if not battle_return or not battle_engagement or distance < 320000:
            errors.append('synchronized natural fire needs a long passive return trip')
        rear['round_sync'] = round_sync_stats(lines[:turn],distance,errors)
    elif settings.get('roundsync') or any('SWROUND ' in line for line in lines):
        errors.append('unexpected conditional rebase on an ordinary battle crossing')
    if floor_projectiles or floor_seam:
        rear['projectiles'] = projectile_floor_stats(lines, errors)
        if floor_seam:
            rear['seam'] = seam_floor_stats(lines, rear['projectiles'], errors)
    if pressure_floor:
        rear['pressure'] = pressure_floor_stats(lines, errors)
    if reserve_floor:
        rear['reserve'] = reserve_floor_stats(lines, errors)
    return dict(rear=rear, metres=float(end[1]), shifts=int(end[2]), epoch=int(end[3]), samples=int(end[4]),
                checked=len(rows), pool_hits=hits, missing=missing, max_pool_error=round(largest,5),
                largest_position_change=round(displacement,4), flight_offset=round(flight, 4),
                observer_drift=round(drift, 4), problems=errors)
