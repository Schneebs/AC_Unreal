using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using Mono.Cecil;
using VirindiViewService;

// Retail ARGB icons use opaque white as the replaceable border mask, not a
// multiplicative tint. Keep those source pixels for the HUD's status icons.
internal static class VvsArtwork
{
    static readonly Dictionary<int,Bitmap> raw=new Dictionary<int,Bitmap>();
    static readonly Dictionary<string,Bitmap> borders=new Dictionary<string,Bitmap>();
    static string path;
    internal static Bitmap Raw(int id)
    {
        id|=0x06000000;
        if(path!=DesktopContext.PortalPath){foreach(var b in raw.Values)b?.Dispose();raw.Clear();path=DesktopContext.PortalPath;}
        if(raw.TryGetValue(id,out var cached))return cached;
        if(String.IsNullOrEmpty(path))return null;
        var bytes=DesktopContext.ReadPortal(id);Bitmap bitmap=null;
        if(bytes!=null&&bytes.Length>=24)
        {
            int type=BitConverter.ToInt32(bytes,4),w=BitConverter.ToInt32(bytes,8),h=BitConverter.ToInt32(bytes,12),format=BitConverter.ToInt32(bytes,16);
            int stride=format==21?4:format==20?3:0;
            if(type==6&&w>0&&h>0&&w<=256&&h<=256&&stride>0&&24+w*h*stride<=bytes.Length)
            {
                bitmap=new Bitmap(w,h);
                for(int y=0;y<h;y++)for(int x=0;x<w;x++)
                {int p=24+(y*w+x)*stride;bitmap.SetPixel(x,y,Color.FromArgb(stride==4?bytes[p+3]:255,bytes[p+2],bytes[p+1],bytes[p]));}
            }
        }
        if(raw.Count<512)raw[id]=bitmap;
        return bitmap;
    }
    static Bitmap Border(string resource,string library)
    {
        if(resource==null||library==null)return null;
        string key=library+"|"+resource;
        if(borders.TryGetValue(key,out var cached))return cached;
        try
        {
            using(var module=ModuleDefinition.ReadModule(library))
            {
                var item=module.Resources.OfType<EmbeddedResource>().FirstOrDefault(r=>r.Name=="VirindiViewService.HudViews.IconBorderBitmaps."+resource+".png");
                if(item!=null)using(var stream=item.GetResourceStream())using(var image=new Bitmap(stream))cached=new Bitmap(image);
            }
        }
        catch(IOException){}catch(UnauthorizedAccessException){}catch(BadImageFormatException){}
        borders[key]=cached;return cached;
    }
    internal static Bitmap Decorated(ACImage image,string library)
    {
        var source=Raw(image.PortalImageID);if(source==null)return null;
        int flag=(int)image.Highlight;flag&=-flag; // Retail uses the first highlight.
        int id=flag==4?100670213:flag==16?100670214:flag==512?100676547:flag==1024?100676546:flag==2048?100676548:0;
        string name=flag==1||flag==8?"Enchanted":flag==32?"Fire":flag==64?"Lightning":flag==128?"Cold":flag==256?"Acid":null;
        var border=id!=0?Raw(id):Border(name,library);
        var output=new Bitmap(source);
        for(int y=0;y<source.Height;y++)for(int x=0;x<source.Width;x++)
            if(source.GetPixel(x,y).ToArgb()==-1)output.SetPixel(x,y,image.NoBorder?Color.Transparent:border!=null?border.GetPixel(x*border.Width/source.Width,y*border.Height/source.Height):image.HasBorderTint?image.Tint:Color.Black);
        return output;
    }
}
