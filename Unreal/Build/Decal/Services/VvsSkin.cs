using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Runtime.InteropServices;
using System.Web.Script.Serialization;
using System.Xml.Linq;
using Mono.Cecil;

internal sealed class VvsSkin
{
    internal readonly Dictionary<string,object> Values=new Dictionary<string,object>();
    internal readonly string Wire,QuotedWire;
    readonly Dictionary<string,object> fills=new Dictionary<string,object>(),images=new Dictionary<string,object>();
    readonly Dictionary<string,string> imageKeys=new Dictionary<string,string>();
    int imageBytes;

    internal VvsSkin(string name,XElement theme,string directory,string library,XElement fallback)
    {
        ModuleDefinition resources=null;
        try
        {
            if(fallback!=null)Read(fallback,null,null,false);
            if(library!=null)
            {
                try{resources=ModuleDefinition.ReadModule(library);}
                catch(IOException){}catch(BadImageFormatException){}catch(UnauthorizedAccessException){}
            }
            Read(theme,directory,resources,fallback!=null);
        }
        finally{resources?.Dispose();}
        var serializer=new JavaScriptSerializer{MaxJsonLength=3*1024*1024};
        Wire=serializer.Serialize(new {name,values=Values,fills,images});
        QuotedWire=serializer.Serialize(Wire);
    }

    static int Hex(string value)
    {
        if(value==null)throw new FormatException();
        return unchecked((int)uint.Parse(value.Trim(),NumberStyles.HexNumber,CultureInfo.InvariantCulture));
    }
    static float Number(XElement node,string key,float fallback=0)
    {
        if(!float.TryParse((string)node.Attribute(key),NumberStyles.Float,CultureInfo.InvariantCulture,out float n)||float.IsNaN(n)||float.IsInfinity(n))return fallback;
        return Math.Max(-8192,Math.Min(8192,n));
    }
    void Read(XElement theme,string directory,ModuleDefinition resources,bool custom)
    {
        foreach(var el in theme.Elements("element").Take(512))
        {
            string key=(string)el.Attribute("name"),value=(string)el.Attribute("value");
            if(String.IsNullOrEmpty(key)||(custom&&!Values.ContainsKey(key)&&!fills.ContainsKey(key)))continue;
            try
            {
                switch((string)el.Attribute("type"))
                {
                    case "string": if(value!=null&&value.Length<=128)Values[key]=value;break;
                    case "color": Values[key]=Hex(value);break;
                    case "bool": if(bool.TryParse(value,out var flag))Values[key]=flag;break;
                    case "int":case "float": Values[key]=Number(el,"value");break;
                    case "filloption":
                        var layers=new List<object>();
                        foreach(var node in el.Elements().Take(32))
                        {
                            var layer=Layer(node,directory,resources,custom);
                            if(layer!=null)layers.Add(layer);
                        }
                        if(layers.Count>0||!el.HasElements)fills[key]=layers;
                        break;
                }
            }
            catch(FormatException){}catch(OverflowException){}
        }
    }
    Dictionary<string,object> Layer(XElement node,string directory,ModuleDefinition resources,bool custom)
    {
        var layer=new Dictionary<string,object>();
        var value=(string)node.Attribute("value");
        switch(node.Name.LocalName.ToLowerInvariant())
        {
            case "color": layer["color"]=Hex(value);break;
            case "gradient" when !custom:layer["color"]=Hex(value);layer["end"]=Hex((string)node.Attribute("end"));break;
            case "portalimage":case "portalimageraw":
                int id=Hex(value);
                if(id>0&&id<=65535)id|=0x06000000;
                if((id>>24)!=6)return null;
                layer["dat"]=id;
                break;
            case "resource" when !custom:
            case "customimage":
                int? tint=!custom && node.Attribute("tint")!=null ? (int?)Hex((string)node.Attribute("tint")) : null;
                string key=Image(value,directory,resources,tint);
                if(key==null)return null;
                layer["image"]=key;
                break;
            default:return null;
        }
        if((string)node.Attribute("mode")=="tile")layer["tile"]=true;
        if(string.Equals((string)node.Attribute("hassourcerect"),"true",StringComparison.OrdinalIgnoreCase))
            layer["crop"]=new[]{Number(node,"srcx"),Number(node,"srcy"),Number(node,"srcw"),Number(node,"srch")};
        if((string)node.Attribute("position")=="pixelrelative")
        {
            bool right=(string)node.Attribute("xfromside")=="right",bottom=(string)node.Attribute("yfromside")=="bottom";
            bool fw=(string)node.Attribute("wtype")=="fromwidth",fh=(string)node.Attribute("htype")=="fromheight";
            layer["a"]=new[]{right?1:0,bottom?1:0,fw?1:0,fh?1:0};
            layer["p"]=new[]{Number(node,"xoffset")*(right?-1:1),Number(node,"yoffset")*(bottom?-1:1),Number(node,"width")*(fw?-1:1),Number(node,"height")*(fh?-1:1)};
        }
        else layer["a"]=new[]{Number(node,"relx"),Number(node,"rely"),Number(node,"relw",1),Number(node,"relh",1)};
        return layer;
    }

    string Image(string value,string directory,ModuleDefinition resources,int? tint)
    {
        if(String.IsNullOrEmpty(value))return null;
        string cacheKey=value+"|"+tint;
        if(imageKeys.TryGetValue(cacheKey,out var key))return key;
        if(imageKeys.Count>=128)return null;
        imageKeys[cacheKey]=null;
        try
        {
            using(var source=OpenImage(value,directory,resources))
            {
                if(source==null||source.Length<24||source.Length>1024*1024)return null;
                var hdr=new byte[24];
                if(source.Read(hdr,0,24)!=24||hdr[0]!=137||hdr[1]!=80||hdr[2]!=78||hdr[3]!=71)return null;
                int w=BigEndian(hdr,16),h=BigEndian(hdr,20);
                if(w<1||h<1||w>512||h>512||imageBytes+w*h*4>1024*1024)return null;
                source.Position=0;
                using(var original=new Bitmap(source))
                using(var bitmap=original.Clone(new Rectangle(0,0,w,h),PixelFormat.Format32bppArgb))
                using(var stream=new MemoryStream())
                {
                    var data=bitmap.LockBits(new Rectangle(0,0,w,h),ImageLockMode.ReadOnly,PixelFormat.Format32bppArgb);
                    try
                    {
                        var row=new byte[w*4];
                        using(var gzip=new GZipStream(stream,CompressionMode.Compress,true))
                            for(int y=0;y<h;y++)
                            {
                                Marshal.Copy(IntPtr.Add(data.Scan0,y*data.Stride),row,0,row.Length);
                                if(tint.HasValue)
                                {
                                    var ink=Color.FromArgb(tint.Value);
                                    for(int x=0;x<row.Length;x+=4)
                                    {
                                        row[x]=ink.B;row[x+1]=ink.G;row[x+2]=ink.R;
                                        row[x+3]=(byte)(row[x+3]*ink.A/255);
                                    }
                                }
                                gzip.Write(row,0,row.Length);
                            }
                    }
                    finally{bitmap.UnlockBits(data);}
                    key="i"+images.Count;
                    images[key]=new {w,h,pixels=Convert.ToBase64String(stream.ToArray())};
                    imageKeys[cacheKey]=key;imageBytes+=w*h*4;return key;
                }
            }
        }
        catch(Exception ex) when(ex is IOException||ex is ArgumentException||ex is UnauthorizedAccessException||ex is ExternalException||ex is OutOfMemoryException||ex is NotSupportedException){return null;}
    }
    static int BigEndian(byte[] b,int i){return b[i]<<24|b[i+1]<<16|b[i+2]<<8|b[i+3];}
    static Stream OpenImage(string name,string directory,ModuleDefinition resources)
    {
        if(resources!=null)
            return (resources.Resources.FirstOrDefault(r=>r.Name==name) as EmbeddedResource)?.GetResourceStream();
        if(directory==null||Path.IsPathRooted(name)||name.Contains(":")||!name.EndsWith(".png",StringComparison.OrdinalIgnoreCase))return null;
        var root=Path.GetFullPath(directory).TrimEnd('\\')+"\\";
        var path=Path.GetFullPath(Path.Combine(root,name));
        if(!path.StartsWith(root,StringComparison.OrdinalIgnoreCase)||!File.Exists(path))return null;
        for(string part=path;part.Length>=root.Length;part=Path.GetDirectoryName(part))
            if((File.GetAttributes(part)&FileAttributes.ReparsePoint)!=0)return null;
        return File.OpenRead(path);
    }
    readonly Dictionary<bool,int[]> tabAdvances=new Dictionary<bool,int[]>();
    internal int TabTextWidth(string label,bool selected)
    {
        if(!tabAdvances.TryGetValue(selected,out var advances))
        {
            // VVS builds a GDI+ glyph atlas and rounds up each advance before summing it.
            var suffix=selected?"_Selected":"_Deselected";
            Values.TryGetValue("TabTextFontName"+suffix,out var face);
            Values.TryGetValue("TabTextFontSize"+suffix,out var points);
            Values.TryGetValue("TabTextFontWeight"+suffix,out var weight);
            using(var bitmap=new Bitmap(30,30))
            using(var graphics=Graphics.FromImage(bitmap))
            using(var font=new Font(face as string??"Times New Roman",points is float pt?Math.Max(1f,Math.Min(128f,pt)):7f,
                weight is float w && w==700?FontStyle.Bold:FontStyle.Regular,GraphicsUnit.Point))
            using(var format=StringFormat.GenericTypographic)
            {
                graphics.TextRenderingHint=System.Drawing.Text.TextRenderingHint.SingleBitPerPixelGridFit;
                advances=new int[95];
                for(int i=0;i<advances.Length;++i)
                {
                    string glyph=i==0?"_":((char)(32+i)).ToString();
                    advances[i]=(int)Math.Ceiling(graphics.MeasureString(glyph,font,new SizeF(1000,1000),format).Width)+(i==0?1:0);
                }
            }
            tabAdvances[selected]=advances;
        }
        int width=0;
        foreach(char c in label)if(c>=32)width+=advances[(c<=126?c:'?')-32];
        return width;
    }
    internal int Size(string key,int fallback)
    {
        return Values.TryGetValue(key,out var value)&&value is float n?Math.Max(1,Math.Min(128,(int)n)):fallback;
    }
    internal void TextStyle(Dictionary<string,object> row,string color,string face="DefaultTextFontFace",string size="DefaultTextFontSize")
    {
        if(!row.ContainsKey("ink")&&Values.TryGetValue(color,out var ink))row["ink"]=ink;
        if(!row.ContainsKey("font")&&Values.TryGetValue(face,out var font))row["font"]=font;
        if(!row.ContainsKey("points"))row["points"]=Size(size,8);
    }
}
