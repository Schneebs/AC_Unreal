using System.Numerics;
using System.Buffers.Binary;
using DatReaderWriter;
using DatReaderWriter.DBObjs;
using DatReaderWriter.Enums;
using DatReaderWriter.Lib.IO;
using DatReaderWriter.Lib.IO.DatBTree;
using DatReaderWriter.Options;
using DatReaderWriter.Types;

// Only a newly created staging copy may be written. The baseline opens read-only.
if (args.Length != 2) throw new ArgumentException("Expected the OneWallTest directory and the Art directory.");
string root = Path.GetFullPath(args[0]);
string staging = Path.Combine(root, "Facility-v2.building");
string baseline = Path.Combine(root, "Retail-994");
using var stock = new DatCollection(baseline, DatAccessType.Read);
const uint roomId = 0x8A020212, stockSetup = 0x0200011F, setupId = 0x020070A0;
const uint mainPart = 0x010070A0, degradeId = 0x110070A0;
const uint wallId = 0x080070A0, textureId = 0x050070A0, imageId = 0x0601F100;
string[] artwork = ["Wall", "Legs", "Top"];
uint[] oldSurfaces = [0x0800037D, 0x08000130, 0x08000131];
var additions = new HashSet<uint>();

void WriteClone<T>(DatDatabase db, T obj, uint newId, DatDatabase original) where T : IDBObj, new()
{
    if (db.Tree.HasFile(newId) || !original.Tree.TryGetFile(obj.Id, out var from)) throw new InvalidDataException($"Unexpected ID {newId:X8}");
    obj.Id = newId;
    if (!db.TryWriteFile(obj, from.Iteration)) throw new IOException($"Writing {newId:X8} failed.");
    if (!db.Tree.TryGetFile(newId, out var entry)) throw new IOException("Missing new index entry.");
    entry.Flags = from.Flags;
    db.Tree.Insert(entry);
    additions.Add(newId);
}

var written = new List<(string FileName, int End, int Root)>();
using (var edited = new DatCollection(staging, DatAccessType.ReadWrite))
{
    if (stock.Local.Iteration.CurrentIteration != 994 || edited.Local.Iteration.CurrentIteration != 994)
        throw new InvalidDataException("Expected a retail 994 client.");
    // The package allocator expects a contiguous run of free sectors. Retail archives
    // have a linked free list. Reserve fresh sectors after EOF and restore the retail
    // list when done, so the original free sectors are never handed to this allocator.
    foreach (DatDatabase db in new DatDatabase[] {edited.Cell, edited.Portal, edited.HighRes})
    {
        db.Header.FreeBlockCount = 0;
        db.Header.FirstFreeBlock = db.Header.LastFreeBlock = db.Header.FileSize;
        db.BlockAllocator.AllocateEmptyBlocks(4096);
    }
    for (int i = 0; i < artwork.Length; ++i)
    {
        var surface = edited.Portal.Get<Surface>(oldSurfaces[i])!;
        // A Surface has no ID in its payload. Its key lives in the archive index.
        surface.Id = oldSurfaces[i];
        var texture = edited.Portal.Get<SurfaceTexture>(surface.OrigTextureId)!;
        if (texture.Textures.Count != 2) throw new InvalidDataException("Expected two quality levels.");
        for (int level = 0; level < 2; ++level)
        {
            var db = level == 0 ? edited.HighRes : edited.Portal;
            var source = level == 0 ? stock.HighRes : stock.Portal;
            var image = db.Get<RenderSurface>(texture.Textures[level])!;
            int size = 512 >> level;
            image.SourceData = File.ReadAllBytes(Path.Combine(args[1], $"{artwork[i]}-{size}.bc1"));
            if (image.SourceData.Length != size * size / 2) throw new InvalidDataException("Invalid BC1 size.");
            image.Width = image.Height = size;
            image.Format = PixelFormat.PFID_DXT1;
            image.DefaultPaletteId = 0;
            uint id = imageId + (uint)(i * 2 + level);
            WriteClone(db, image, id, source);
            texture.Textures[level] = id;
        }
        surface.OrigTextureId = textureId + (uint)i;
        WriteClone(edited.Portal, texture, surface.OrigTextureId, stock.Portal);
        WriteClone(edited.Portal, surface, wallId + (uint)i, stock.Portal);
    }
    var setup = edited.Portal.Get<Setup>(stockSetup)!;
    var full = edited.Portal.Get<GfxObj>(setup.Parts.Single())!;
    var levels = edited.Portal.Get<GfxObjDegradeInfo>(full.DIDDegrade)!;
    for (int i = 0; i < levels.Degrades.Count; ++i)
    {
        var level = levels.Degrades[i];
        if (level.Id == 0) continue;
        var part = i == 0 ? full : edited.Portal.Get<GfxObj>(level.Id)!;
        if (!part.Surfaces.SequenceEqual(oldSurfaces.Skip(1))) throw new InvalidDataException("Unexpected table slots.");
        part.Surfaces = [wallId + 1, wallId + 2];
        if (i == 0)
        {
            RoundTop(part);
            part.DIDDegrade = degradeId;
        }
        level.Id = mainPart + (uint)i;
        WriteClone(edited.Portal, part, level.Id, stock.Portal);
    }
    WriteClone(edited.Portal, levels, degradeId, stock.Portal);
    setup.Parts[0] = mainPart;
    WriteClone(edited.Portal, setup, setupId, stock.Portal);
    var room = edited.Cell.Get<EnvCell>(roomId)!;
    if (room.StaticObjects.Count(s => s.Id == stockSetup) != 2 || room.Surfaces.Count(s => s == 0x037D) != 2)
        throw new InvalidDataException("Unexpected Facility Hub layout.");
    foreach (var stab in room.StaticObjects.Where(s => s.Id == stockSetup)) stab.Id = setupId;
    for (int i = 0; i < room.Surfaces.Count; ++i)
        if (room.Surfaces[i] == 0x037D) room.Surfaces[i] = (ushort)(wallId & 0xFFFF);
    if (!stock.Cell.Tree.TryGetFile(roomId, out var oldRoom) || !edited.Cell.TryWriteFile(room, oldRoom.Iteration))
        throw new IOException("Could not save arrival room.");
    foreach (DatDatabase db in new DatDatabase[] {edited.Cell, edited.Portal, edited.HighRes})
        written.Add((Path.GetFileName(db.Options.FilePath), db.Header.FirstFreeBlock, db.Header.RootBlock));
}
foreach (var (fileName, end, treeRoot) in written)
{
    const int datHeader = 0x140;
    DatDatabase source = new DatDatabase[] {stock.Cell, stock.Portal, stock.HighRes}.Single(db => Path.GetFileName(db.Options.FilePath) == fileName);
    using var output = File.Open(Path.Combine(staging, fileName), FileMode.Open, FileAccess.ReadWrite, FileShare.None);
    var header = new byte[DatHeader.SIZE];
    source.BlockAllocator.ReadBytes(header, 0, 0, header.Length);
    if (end < source.Header.FileSize || end > output.Length) throw new InvalidDataException("Invalid appended sector extent.");
    BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(datHeader + 8), end);
    BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(datHeader + 32), treeRoot);
    output.Write(header);
    output.SetLength(end);
}

// Compare the unpacked record bytes of every stock asset, including the iteration records and HUD.
using var check = new DatCollection(staging, DatAccessType.Read);
foreach (var (original, changed) in new (DatDatabase, DatDatabase)[] {(stock.Cell, check.Cell),
         (stock.Portal, check.Portal), (stock.HighRes, check.HighRes), (stock.Local, check.Local)})
{
    var originalIds = original.Tree.Select(f => f.Id).ToHashSet();
    foreach (var file in changed.Tree)
        if (!originalIds.Contains(file.Id) && !additions.Contains(file.Id)) throw new InvalidDataException($"Unexpected new asset {file.Id:X8}");
    foreach (var file in original.Tree)
    {
        if (!changed.Tree.TryGetFile(file.Id, out var current) || file.Iteration != current.Iteration)
            throw new InvalidDataException($"Lost record or changed version {file.Id:X8}");
        if (file.Id == roomId && original == stock.Cell) continue;
        if (!original.TryGetFileBytes(file.Id, out var a) || !changed.TryGetFileBytes(file.Id, out var b) || !a.AsSpan().SequenceEqual(b))
            throw new InvalidDataException($"Unexpected change to {file.Id:X8}");
    }
    Console.WriteLine($"{Path.GetFileName(original.Options.FilePath)}: verified {originalIds.Count:N0} stock records, iteration {changed.Iteration.CurrentIteration}.");
}
Console.WriteLine($"Verified {additions.Count} additional art records and one edited arrival room.");

static void RoundTop(GfxObj part)
{
    var vertices = part.VertexArray.Vertices;
    var top = part.Polygons.Where(p => p.Value.PosSurface == 1).ToArray();
    if (top.Length != 6) throw new InvalidDataException("Expected six tabletop faces.");
    var positions = top.SelectMany(p => p.Value.VertexIds).Select(id => vertices[(ushort)id].Origin).ToList();
    Vector3 lo = positions.Aggregate(Vector3.Min), hi = positions.Aggregate(Vector3.Max);
    var radii = new Vector3(.038f, .038f, .025f);
    var subFaces = new Dictionary<ushort, List<ushort>>();
    int nextVertex = vertices.Keys.Max() + 1, nextPolygon = part.Polygons.Keys.Max() + 1;
    float[] Ticks(Vector3 edge)
    {
        float r = (Vector3.Normalize(edge) * radii).Length() / edge.Length();
        return [0, r/3, 2*r/3, r, 1-r, 1-2*r/3, 1-r/3, 1];
    }
    foreach (var (id, face) in top)
    {
        var v = face.VertexIds.Select(k => vertices[(ushort)k]).ToArray();
        var uv = v.Select((p, i) => p.UVs[face.PosUVIndices[i]]).Select(t => new Vector2(t.U, t.V)).ToArray();
        var du = v[1].Origin - v[0].Origin;
        var dv = v[3].Origin - v[0].Origin;
        var us = Ticks(du); var vs = Ticks(dv);
        var grid = new short[vs.Length, us.Length];
        for (int y = 0; y < vs.Length; ++y)
        for (int x = 0; x < us.Length; ++x)
        {
            float u = us[x], w = vs[y];
            var point = v[0].Origin + u * du + w * dv;
            var core = Vector3.Clamp(point, lo + radii, hi - radii);
            var s = Vector3.Normalize((point - core) / radii);
            var coords = Vector2.Lerp(Vector2.Lerp(uv[0], uv[1], u), Vector2.Lerp(uv[3], uv[2], u), w);
            short key = checked((short)nextVertex++);
            grid[y,x] = key;
            vertices.Add((ushort)key, new SWVertex { Origin = core + radii * s, Normal = Vector3.Normalize(s / radii),
                UVs = [new Vec2Duv { U = coords.X, V = coords.Y }] });
        }
        var children = subFaces[id] = [];
        void Triangle(short a, short b, short c)
        {
            ushort key = children.Count == 0 ? id : checked((ushort)nextPolygon++);
            part.Polygons[key] = new Polygon { Stippling = face.Stippling, SidesType = face.SidesType,
                PosSurface = face.PosSurface, NegSurface = face.NegSurface, VertexIds = [a,b,c],
                PosUVIndices = [0,0,0], NegUVIndices = [] };
            children.Add(key);
        }
        for (int y = 0; y < vs.Length - 1; ++y)
        for (int x = 0; x < us.Length - 1; ++x)
        {
            Triangle(grid[y,x], grid[y,x+1], grid[y+1,x+1]);
            Triangle(grid[y,x], grid[y+1,x+1], grid[y+1,x]);
        }
    }
    void UpdateDrawingTree(DrawingBSPNode? node)
    {
        if (node is null) return;
        if (node.Polygons is { Count: > 0 })
            node.Polygons = node.Polygons.SelectMany<ushort, ushort>(p => subFaces.TryGetValue(p, out var faces) ? faces : [p]).ToList();
        UpdateDrawingTree(node.PosNode);
        UpdateDrawingTree(node.NegNode);
    }
    UpdateDrawingTree(part.DrawingBSP.Root);
    Console.WriteLine($"Rounded near table: {part.Polygons.Count} draw polygons, {part.PhysicsPolygons.Count} original collision polygons.");
}
