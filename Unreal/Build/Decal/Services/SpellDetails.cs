using System;
using System.IO;
using System.Linq;
using System.Text;

namespace Decal.Filters
{
    public partial class Spell
    {
        public string Description {get;internal set;}="";
        public int IconId {get;internal set;}
        public int Generation {get;internal set;}
        public int Mana {get;internal set;}
        public int SortKey {get;internal set;}
        public float Speed {get;internal set;}
        public int CasterEffect {get;internal set;}
        public int TargetEffect {get;internal set;}
        public int TargetMask {get;internal set;}
        public int Type {get;internal set;}
        public float Unknown3 {get;internal set;}
        public int Unknown4 {get;internal set;}
        public double Unknown5 {get;internal set;}=-1;
        public int Unknown6 {get;internal set;}
        public int Unknown7 {get;internal set;}
        public int Unknown8 {get;internal set;}
        public int Unknown9 {get;internal set;}
        public int Unknown10 {get;internal set;}
        public bool IsDebuff=>(Flags&0x10)!=0;
        public bool IsIrresistible=>(Flags&4)!=0;
        public bool IsFastWindup=>(Flags&0x4000)!=0;
    }
}

// Extra FileService fields come from the same local portal DAT as the client's
// spell table. Read it once, rather than rereading the DAT for each MagTools query.
internal static class SpellDetails
{
    static string String(BinaryReader reader)
    {
        int count=reader.ReadUInt16();if(count==65535)count=reader.ReadInt32();
        if(count<0||count>reader.BaseStream.Length-reader.BaseStream.Position)throw new InvalidDataException("Invalid spell string");
        var bytes=reader.ReadBytes(count);
        for(int i=0;i<bytes.Length;i++)bytes[i]=(byte)((bytes[i]<<4)|(bytes[i]>>4));
        reader.BaseStream.Position=(reader.BaseStream.Position+3)&~3L;
        return Encoding.GetEncoding(1252).GetString(bytes);
    }
    internal static void Load(Decal.Filters.SpellTable table)
    {
        var bytes=DesktopContext.ReadPortal(0x0e00000e);if(bytes==null)return;
        var known=table.Rows.ToDictionary(s=>s.Id);
        using(var r=new BinaryReader(new MemoryStream(bytes,false)))
        {
            if(r.ReadInt32()!=0x0e00000e)throw new InvalidDataException("Invalid spell table");
            int count=r.ReadUInt16();r.ReadUInt16();
            for(int i=0;i<count;i++)
            {
                int id=r.ReadInt32();
                var s=known.TryGetValue(id,out var current)?current:new Decal.Filters.Spell();
                String(r);s.Description=String(r);r.ReadInt32();s.IconId=r.ReadInt32();r.ReadInt32();r.ReadInt32();
                s.Mana=r.ReadInt32();r.ReadSingle();r.ReadSingle();r.ReadInt32();s.Unknown3=r.ReadSingle();
                s.Generation=r.ReadInt32();s.Speed=r.ReadSingle();s.Type=r.ReadInt32();s.Unknown4=r.ReadInt32();
                double duration=(s.Type==1||s.Type==7||s.Type==12)?r.ReadDouble():-1;
                s.Unknown5=(s.Type==1||s.Type==12)?r.ReadDouble():-1;
                for(int j=0;j<8;j++)r.ReadInt32();
                s.CasterEffect=r.ReadInt32();s.TargetEffect=r.ReadInt32();
                s.Unknown6=r.ReadInt32();s.Unknown7=r.ReadInt32();s.Unknown8=r.ReadInt32();s.Unknown9=r.ReadInt32();
                s.SortKey=r.ReadInt32();s.TargetMask=r.ReadInt32();s.Unknown10=r.ReadInt32();
                if(s.Type==7)s.Duration=duration;
            }
        }
    }
}
