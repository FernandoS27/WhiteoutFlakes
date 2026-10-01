-- Imports one FBX / OBJ into an empty 3ds Max scene and writes what Max made of
-- it (FBX_OBJ_DESIGN §11, gates 1-3): Autodesk's own reader is the answer key.
--
--   set WDX_ORACLE_IN=<model>  WDX_ORACLE_OUT=<dump.txt>  WDX_ORACLE_FRAMES=0,10,20
--   3dsmaxbatch.exe max_dump.ms
--
-- One record per line, `|`-separated:
--   ok|<imported>                      the importer's own answer
--   node|<name>|<class>|<verts>|<faces>|<parent>
--   range|<start frame>|<end frame>    fps|<frames per second>
--   pose|<frame>|<name>|<12 floats: the world matrix rows, Max row vectors>
--   vert|<frame>|<name>|<x>|<y>|<z>    every evaluated (skinned) vertex, world space
(
    local source = systemTools.getEnvVariable "WDX_ORACLE_IN"
    local target = systemTools.getEnvVariable "WDX_ORACLE_OUT"
    local framesText = systemTools.getEnvVariable "WDX_ORACLE_FRAMES"
    local frames = #()
    if framesText != undefined do
        for item in (filterString framesText ",") do append frames (item as float)

    resetMaxFile #noPrompt
    local imported = false
    if (toLower (getFilenameType source)) == ".fbx" then (
        FBXImporterSetParam "Mode" #create
        FBXImporterSetParam "Animation" true
        FBXImporterSetParam "Skin" true
        FBXImporterSetParam "Cameras" true
        FBXImporterSetParam "Lights" true
        imported = importFile source #noPrompt using:FBXIMP
    ) else (
        imported = importFile source #noPrompt
    )

    local out = createFile target
    format "ok|%\n" imported to:out
    local fmt = ".6f"
    fn num v = formattedPrint v format:".6f"

    for o in objects do (
        local verts = 0
        local faces = 0
        if superClassOf o == GeometryClass and canConvertTo o TriMeshGeometry do (
            local m = snapshotAsMesh o
            verts = m.numverts
            faces = m.numfaces
            free m
        )
        local parentName = if o.parent != undefined then o.parent.name else ""
        format "node|%|%|%|%|%\n" o.name ((classOf o) as string) verts faces parentName to:out
    )
    format "range|%|%\n" animationRange.start.frame animationRange.end.frame to:out
    format "fps|%\n" frameRate to:out

    for t in frames do (
        at time t (
            for o in objects do (
                local m = o.transform
                format "pose|%|%|%|%|%|%|%|%|%|%|%|%|%|%\n" t o.name \
                    (num m.row1.x) (num m.row1.y) (num m.row1.z) \
                    (num m.row2.x) (num m.row2.y) (num m.row2.z) \
                    (num m.row3.x) (num m.row3.y) (num m.row3.z) \
                    (num m.row4.x) (num m.row4.y) (num m.row4.z) to:out
                if superClassOf o == GeometryClass and canConvertTo o TriMeshGeometry do (
                    local snap = snapshotAsMesh o
                    for i = 1 to snap.numverts do (
                        local p = getVert snap i
                        format "vert|%|%|%|%|%\n" t o.name (num p.x) (num p.y) (num p.z) to:out
                    )
                    free snap
                )
            )
        )
    )
    close out
    quitMax #noPrompt
)
