using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;

internal static class DesktopContext
{
    internal static Rectangle Window,World;
    internal static string PortalPath;
    static readonly Dictionary<int,Rectangle> regions=new Dictionary<int,Rectangle>();
    internal static Rectangle Region(int id)=>regions.TryGetValue(id,out var bounds)?bounds:Rectangle.Empty;
    internal static void SetBounds(int id,bool resize,int first,int second)
    {
        if(!regions.TryGetValue(id,out var bounds) || bounds.Width<=0 || bounds.Height<=0)return;
        if(resize)
        {
            if(first<=0 || second<=0)return;
            bounds.Size=new Size(first,second);
        }
        else bounds.Location=new Point(first,second);
        if(regions[id]==bounds)return;
        regions[id]=bounds;
        DecalHost.Output.WriteLine("ACTION\t"+Decal.Adapter.CoreManager.Current.CharacterFilter.Id+"\tWINDOWRECT\t"+id+"\t"+
            bounds.X+"\t"+bounds.Y+"\t"+bounds.Width+","+bounds.Height);
    }
    static readonly Dictionary<string,int> keys=new Dictionary<string,int>(StringComparer.OrdinalIgnoreCase);
    internal static int Key(string name){return name!=null && keys.TryGetValue(name,out var key)?key:0;}
    internal static int MovementBit(int key)
    {
        if(key==0)return 0;
        if(key==Key("MovementForward"))return 1;
        if(key==Key("MovementWalkMode"))return 4;
        if(key==Key("MovementTurnLeft"))return 8;
        if(key==Key("MovementTurnRight"))return 16;
        if(key==Key("MovementStrafeLeft"))return 32;
        if(key==Key("MovementStrafeRight"))return 64;
        if(key==Key("MovementBackup"))return 128;
        // The original vTank steering routine also posts fixed arrow keys.
        return key==38?1:key==160?4:key==37?8:key==39?16:0;
    }
    internal static bool Apply(string[] fields,Action resized=null,Action resetGraphics=null)
    {
        switch(fields[0])
        {
            case "DATPATH":PortalPath=DecalHost.Decode(fields[1]);return true;
            case "MAGWINDOW":Legacy.MagClient.Window=new IntPtr(unchecked((int)UInt32.Parse(fields[1])));return true;
            case "UIREGION":regions[int.Parse(fields[1])]=new Rectangle(int.Parse(fields[2]),int.Parse(fields[3]),int.Parse(fields[4]),int.Parse(fields[5]));return true;
            case "KEYMAP":
                Companion.ReleaseMappedKeys();
                keys.Clear();
                for(int i=1;i+1<fields.Length;i+=2)keys[fields[i]]=int.Parse(fields[i+1]);
                return true;
            case "REGIONS":
                var window=new Rectangle(0,0,int.Parse(fields[1]),int.Parse(fields[2]));
                var world=new Rectangle(int.Parse(fields[3]),int.Parse(fields[4]),int.Parse(fields[5]),int.Parse(fields[6]));
                if(Window!=window || World!=world)
                {
                    bool resizedWindow=!Window.IsEmpty && Window.Size!=window.Size;
                    Window=window;World=world;
                    Companion.SetClientArea(Window.Size);
                    resized?.Invoke();
                    if(resizedWindow)
                    {
                        Decal.Interop.Render.RenderService.Instance.Reset();
                        resetGraphics?.Invoke();
                        VirindiViewService.Service.ResetDevice();
                    }
                }
                return true;
            default:return false;
        }
    }

    // Read only the B-tree search path and the requested file's sector chain.
    // Decal FileService reads synchronously, including during plugin Startup.
    internal static byte[] ReadPortal(int objectId)
    {
        if(string.IsNullOrEmpty(PortalPath))return null;
        try
        {
            using(var file=new FileStream(PortalPath,FileMode.Open,FileAccess.Read,FileShare.ReadWrite|FileShare.Delete))
            using(var reader=new BinaryReader(file))
            {
                file.Position=0x144;
                int block=reader.ReadInt32();
                if(block<=4 || block>file.Length)return null;
                file.Position=0x160;
                uint node=reader.ReadUInt32(), id=unchecked((uint)objectId);
                var visited=new HashSet<uint>();
                while(node!=0 && visited.Count<64 && visited.Add(node))
                {
                    byte[] dir=Chain(reader,node,62*4+4+61*24,block);
                    int count=BitConverter.ToInt32(dir,248);
                    if(count<0||count>61)return null;
                    int i=0;
                    for(;i<count;++i)
                    {
                        int offset=252+i*24;
                        uint entry=BitConverter.ToUInt32(dir,offset+4);
                        if(entry==id)return Chain(reader,BitConverter.ToUInt32(dir,offset+8),BitConverter.ToInt32(dir,offset+12),block);
                        if(entry>id)break;
                    }
                    node=BitConverter.ToUInt32(dir,4*i);
                }
            }
        }
        catch(IOException){}
        catch(UnauthorizedAccessException){}
        catch(InvalidDataException){}
        return null;
    }
    static byte[] Chain(BinaryReader reader,uint sector,int size,int block)
    {
        var file=reader.BaseStream;
        if(size<0 || size>file.Length || size>256*1024*1024)throw new InvalidDataException();
        var bytes=new byte[size];int offset=0;
        var visited=new HashSet<uint>();
        while(offset<size)
        {
            if(sector==0 || (long)sector+4>file.Length || !visited.Add(sector))throw new InvalidDataException();
            file.Position=sector;
            sector=reader.ReadUInt32();
            int needed=sector==0?size-offset:block-4;
            if(needed>size-offset || needed>file.Length-file.Position)throw new InvalidDataException();
            int end=offset+needed;
            while(offset<end)
            {
                int read=file.Read(bytes,offset,end-offset);
                if(read==0)throw new EndOfStreamException();
                offset+=read;
            }
        }
        return bytes;
    }
}
