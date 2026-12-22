using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Windows.Forms;

namespace VirindiViewService
{
    // Straight-alpha render targets remain in the helper; the game uploads UI pixels.
    public interface IRenderTarget
    {
        void Fill(Rectangle rect,Color color);
        void PushClipRect(Rectangle rect);
        void PopClipRect();
        void DrawPortalImage(int id,Rectangle destination);
        void DrawImage(Bitmap image,Rectangle destination,Color colorKey);
        void BeginRender();
        void EndRender();
        void BeginText(string face,float size,int weight,bool italic,int shadowsize,int shadowalpha);
        void EndText();
        void WriteText(string text,Color color,Color shadow,WriteTextFormats flags,Rectangle rect);
    }
    public sealed class DxHud : IDisposable
    {
        internal static readonly List<DxHud> DrawList=new List<DxHud>();
        internal static int ListRevision;
        public DxTexture Texture {get;}
        public bool Enabled {get;set;}
        public Point Location {get;set;}
        public int Alpha {get;set;}=255;
        int priority;
        public int ZPriority {get=>priority;set{if(priority!=value)DrawList_Add(value);}}
        public DxHud(Point location,Size size,int zPriority)
        {
            Texture=new DxTexture(size);
            Location=location;
            DrawList_Add(zPriority);
        }
        public void DrawList_Add(int value)
        {
            if(Texture.IsDisposed)return;
            DrawList.Remove(this);
            priority=value;
            int index=DrawList.FindIndex(h=>h.priority>value);
            DrawList.Insert(index<0?DrawList.Count:index,this);
            ++ListRevision;
        }
        public void MoveToTop()=>DrawList_Add(priority);
        public void DrawList_Remove(){if(DrawList.Remove(this))++ListRevision;}
        public void Dispose(){DrawList_Remove();Texture.Dispose();}
    }
    public sealed class DxTexture : IRenderTarget, IDisposable
    {
        internal Bitmap Bitmap;
        internal Graphics Canvas;
        readonly Stack<GraphicsState> clips=new Stack<GraphicsState>();
        sealed class PendingImage : IDisposable
        {
            internal int Id;internal Rectangle Source,Destination;
            internal Matrix Transform;internal Region Clip;
            public void Dispose(){Transform.Dispose();Clip.Dispose();}
        }
        readonly List<PendingImage> pending=new List<PendingImage>();
        int resolvedRevision=-1;
        Font font;
        int shadowSize,shadowAlpha;
        public bool IsDisposed {get;private set;}
        public int Width {get{return Bitmap.Width;}}
        public int Height {get{return Bitmap.Height;}}
        public DxTexture(Size size)
        {
            if(size.Width<1||size.Height<1||size.Width>4096||size.Height>4096)throw new ArgumentOutOfRangeException(nameof(size));
            Bitmap=new Bitmap(size.Width,size.Height,PixelFormat.Format32bppArgb);
            Canvas=Graphics.FromImage(Bitmap);Canvas.PixelOffsetMode=PixelOffsetMode.Half;
            Canvas.TextRenderingHint=System.Drawing.Text.TextRenderingHint.SingleBitPerPixelGridFit;
        }
        public DxTexture(Bitmap image):this(image.Size){Canvas.DrawImageUnscaled(image,0,0);}
        public void BeginRender(){if(IsDisposed)throw new ObjectDisposedException(nameof(DxTexture));}
        internal int Revision {get;private set;}
        public void EndRender(){Canvas.Flush();++Revision;}
        public void Clear()
        {
            if(IsDisposed)throw new ObjectDisposedException(nameof(DxTexture));
            foreach(var image in pending)image.Dispose();
            pending.Clear();
            Fill(new Rectangle(0,0,Width,Height),Color.Black);
        }
        public void FlushSprite(){ResolveImages();Canvas.Flush();}
        internal void Clear(Rectangle region)
        {foreach(var image in pending)image.Dispose();pending.Clear();var mode=Canvas.CompositingMode;Canvas.CompositingMode=CompositingMode.SourceCopy;Fill(region,Color.Transparent);Canvas.CompositingMode=mode;}
        public void Fill(Rectangle rect,Color color){using(var brush=new SolidBrush(color))Canvas.FillRectangle(brush,rect);}
        public void PushClipRect(Rectangle rect){clips.Push(Canvas.Save());Canvas.SetClip(rect,CombineMode.Intersect);}
        public void PopClipRect(){if(clips.Count>0)Canvas.Restore(clips.Pop());}
        public void DrawImage(Bitmap image,Rectangle destination,Color colorKey)
        {
            using(var attrs=new ImageAttributes())
            {if(colorKey.A!=0)attrs.SetColorKey(colorKey,colorKey);Canvas.DrawImage(image,destination,0,0,image.Width,image.Height,GraphicsUnit.Pixel,attrs);}
        }
        public void DrawTexture(DxTexture image,Rectangle destination){DrawTexture(image,new Rectangle(0,0,image.Width,image.Height),destination);}
        public void DrawTexture(DxTexture image,Rectangle source,Rectangle destination){image.ResolveImages();Canvas.DrawImage(image.Bitmap,destination,source,GraphicsUnit.Pixel);}
        public void DrawTextureWithTransform(DxTexture image,Microsoft.DirectX.Matrix transform,int tint)
        {DrawTextureWithTransform(image,new Rectangle(0,0,image.Width,image.Height),transform,tint);}
        public void DrawTextureWithTransform(DxTexture image,Rectangle source,Microsoft.DirectX.Matrix transform,int tint)
        {
            var state=Canvas.Save();
            try
            {
                using(var affine=new Matrix(transform.M11,transform.M12,transform.M21,transform.M22,transform.M41,transform.M42))
                    Canvas.MultiplyTransform(affine);
                DrawTextureTinted(image,source,new Rectangle(Point.Empty,source.Size),tint);
            }
            finally{Canvas.Restore(state);}
        }
        public void DrawLine(PointF start,PointF end,Color color,float width)
        {
            using(var pen=new Pen(color,width))Canvas.DrawLine(pen,start,end);
        }
        public void DrawLines(Microsoft.DirectX.Vector2[] starts,Microsoft.DirectX.Vector2[] ends,Microsoft.DirectX.Matrix transform,Color[] colors,float width)
        {
            if(starts.Length==0)return;
            if(ends.Length!=starts.Length || colors.Length!=starts.Length)throw new ArgumentException("Each line needs two endpoints and a color.");
            var from=Microsoft.DirectX.Vector2.TransformCoordinate(starts,transform);
            var to=Microsoft.DirectX.Vector2.TransformCoordinate(ends,transform);
            // D3D9's transformed line vertices use integer pixel centers.
            var offset=Canvas.PixelOffsetMode;
            try
            {
                Canvas.PixelOffsetMode=PixelOffsetMode.None;
                using(var pen=new Pen(Color.White,width))
                    for(int i=0;i<starts.Length;i++)
                    {
                        pen.Color=colors[i];
                        Canvas.DrawLine(pen,from[i].X,from[i].Y,to[i].X,to[i].Y);
                    }
            }
            finally{Canvas.PixelOffsetMode=offset;}
        }
        public void DrawTextureTinted(DxTexture image,Rectangle source,Rectangle destination,int tint)
        {
            image.ResolveImages();
            using(var attributes=Tint(Color.FromArgb(tint)))
                Canvas.DrawImage(image.Bitmap,destination,source.X,source.Y,source.Width,source.Height,GraphicsUnit.Pixel,attributes);
        }
        public void DrawTextureRotated(DxTexture image,Rectangle source,Point center,int tint,float radians)
        {
            image.ResolveImages();
            var saved=Canvas.Save();
            try
            {
                Canvas.TranslateTransform(center.X,center.Y);Canvas.RotateTransform(radians*180f/(float)Math.PI);
                using(var attributes=Tint(Color.FromArgb(tint)))
                    Canvas.DrawImage(image.Bitmap,new Rectangle(-source.Width/2,-source.Height/2,source.Width,source.Height),source.X,source.Y,source.Width,source.Height,GraphicsUnit.Pixel,attributes);
            }
            finally{Canvas.Restore(saved);}
        }
        internal static ImageAttributes Tint(Color color)
        {var attributes=new ImageAttributes();attributes.SetColorMatrix(new ColorMatrix {Matrix00=color.R/255f,Matrix11=color.G/255f,Matrix22=color.B/255f,Matrix33=color.A/255f});return attributes;}
        public void TileTexture(DxTexture image,Rectangle destination)
        {image.ResolveImages();using(var brush=new TextureBrush(image.Bitmap,WrapMode.Tile)){brush.TranslateTransform(destination.X,destination.Y);Canvas.FillRectangle(brush,destination);}}
        public void DrawPortalImage(int id,Rectangle destination)
        {DrawPortal(id,Rectangle.Empty,destination);}
        public void DrawPortalImageNoBorder(int id,Rectangle destination)
        {DrawPortal(id,Rectangle.Empty,destination);}
        public void DrawPortalImageEx(int id,int alpha,Rectangle source,Rectangle destination)
        {DrawPortal(id,source,destination);}
        void DrawPortal(int id,Rectangle source,Rectangle destination)
        {
            var bitmap=Service.PortalBitmap?.Invoke(id);
            if(bitmap!=null){if(source.IsEmpty)Canvas.DrawImage(bitmap,destination);else Canvas.DrawImage(bitmap,destination,source,GraphicsUnit.Pixel);return;}
            // HUDs builds and retains its bar textures during Login, before the
            // game's asynchronous DAT-art reply. Complete those cached targets
            // when they are next drawn instead of retaining blank textures.
            if(pending.Count<256)pending.Add(new PendingImage {Id=id,Source=source,Destination=destination,Transform=Canvas.Transform,Clip=Canvas.Clip});
        }
        internal void ResolveImages()
        {
            if(pending.Count==0||resolvedRevision==Service.PortalRevision)return;
            resolvedRevision=Service.PortalRevision;
            for(int i=0;i<pending.Count;)
            {
                var image=pending[i];var bitmap=Service.PortalBitmap?.Invoke(image.Id);if(bitmap==null){++i;continue;}
                var saved=Canvas.Save();
                try{Canvas.Transform=image.Transform;Canvas.Clip=image.Clip;if(image.Source.IsEmpty)Canvas.DrawImage(bitmap,image.Destination);else Canvas.DrawImage(bitmap,image.Destination,image.Source,GraphicsUnit.Pixel);}
                finally{Canvas.Restore(saved);image.Dispose();pending.RemoveAt(i);}
            }
        }
        public void BeginText(string face,int height,int weight,bool italic)=>BeginText(face,height,weight,italic,0,0);
        public void BeginText(string face,float size,int weight,bool italic,int shadowsize,int shadowalpha)
        {EndText();font=MakeFont(face,size,weight,italic);shadowSize=Math.Max(0,Math.Min(8,shadowsize));shadowAlpha=Math.Max(0,Math.Min(255,shadowalpha));}
        public void EndText(){font?.Dispose();font=null;}
        internal static Font MakeFont(string face,float size,int weight,bool italic)
        {return new Font(String.IsNullOrWhiteSpace(face)?"Times New Roman":face,Math.Max(1,Math.Min(96,size)),(weight>=700&&!italic?FontStyle.Bold:FontStyle.Regular)|(italic?FontStyle.Italic:0),GraphicsUnit.Point);}
        internal static StringFormat Format(WriteTextFormats flags)
        {
            var format=new StringFormat(StringFormat.GenericTypographic);
            if((flags&WriteTextFormats.Center)!=0)format.Alignment=StringAlignment.Center;
            else if((flags&WriteTextFormats.Right)!=0)format.Alignment=StringAlignment.Far;
            if((flags&WriteTextFormats.VerticalCenter)!=0)format.LineAlignment=StringAlignment.Center;
            else if((flags&WriteTextFormats.Bottom)!=0)format.LineAlignment=StringAlignment.Far;
            if((flags&WriteTextFormats.SingleLine)!=0)format.FormatFlags|=StringFormatFlags.NoWrap;
            if((flags&WriteTextFormats.NoClip)!=0)format.FormatFlags|=StringFormatFlags.NoClip;
            if((flags&WriteTextFormats.RightToLeftReading)!=0)format.FormatFlags|=StringFormatFlags.DirectionRightToLeft;
            return format;
        }
        public void WriteText(string text,Color color,WriteTextFormats flags,Rectangle rect)=>WriteText(text,color,Color.Black,flags,rect);
        public void WriteText(string text,Color color,Color shadow,WriteTextFormats flags,Rectangle rect)
        {
            using(var format=Format(flags))
            {
                if(shadowSize>0&&shadowAlpha>0)using(var brush=new SolidBrush(Color.FromArgb(shadow.A*shadowAlpha/255,shadow)))
                    Canvas.DrawString(text,font??SystemFonts.DefaultFont,brush,new Rectangle(rect.X+shadowSize,rect.Y+shadowSize,rect.Width,rect.Height),format);
                using(var brush=new SolidBrush(color))Canvas.DrawString(text,font??SystemFonts.DefaultFont,brush,rect,format);
            }
        }
        internal static Rectangle Measure(string text,WriteTextFormats flags,string face,float size,int weight,bool italic,int width)
        {
            using(var bitmap=new Bitmap(1,1))using(var canvas=Graphics.FromImage(bitmap))using(var font=MakeFont(face,size,weight,italic))using(var format=Format(flags))
            {var measured=canvas.MeasureString(text??"",font,width>0?width:int.MaxValue,format);return new Rectangle(0,0,(int)Math.Ceiling(measured.Width),(int)Math.Ceiling(measured.Height));}
        }
        public Rectangle MeasureText(string text,WriteTextFormats flags,string face,int height,int weight,bool italic){return Measure(text,flags,face,height,weight,italic,0);}
        public Rectangle MeasureText(string text,WriteTextFormats flags,string face,float height,int weight,bool italic,int shadowSize)
        {
            var result=Measure(text,flags,face,height,weight,italic,0);
            result.Width+=Math.Max(0,shadowSize);
            result.Height+=Math.Max(0,shadowSize);
            return result;
        }
        public void Dispose(){if(IsDisposed)return;IsDisposed=true;foreach(var image in pending)image.Dispose();pending.Clear();EndText();Canvas.Dispose();Bitmap.Dispose();}
    }
}
namespace VirindiViewService.Controls
{
    public class HudEmulator : HudControl
    {
        public delegate void delClearRegion(DxTexture target,Rectangle region);
        public delegate void delDraw(HudEmulator caller,DxTexture target,Rectangle region,delClearRegion clear);
        public event delDraw Draw;
        public bool LeaveSurfaceInBeginRender {get;set;}
        public Rectangle DrawCommandRegion {get;private set;}
        public HudEmulator():base(new Panel()){}
        public override void DrawNow(DxTexture target)
        {
            base.DrawNow(target);
            DrawCommandRegion=renderBounds;
            Draw?.Invoke(this,target,renderBounds,(texture,region)=>texture.Clear(region));
        }
    }
    public partial class HudControl
    {
        DxTexture target;
        internal Rectangle renderBounds;
        int portalRevision=-1;
        internal int Revision;
        internal Bitmap Render(Rectangle bounds)
        {
            if(bounds.Width>2048||bounds.Height>2048)return null;
            if(target==null||target.Bitmap.Size!=bounds.Size){target?.Dispose();target=new DxTexture(bounds.Size);Dirty=true;}
            if(Dirty||portalRevision!=Service.PortalRevision||renderBounds!=bounds)
            {
                Dirty=false;portalRevision=Service.PortalRevision;renderBounds=bounds;
                target.Canvas.ResetTransform();target.Clear(new Rectangle(Point.Empty,bounds.Size));target.Canvas.TranslateTransform(-bounds.X,-bounds.Y);
                target.PushClipRect(bounds);
                try{DrawNow(target);target.EndRender();++Revision;}
                finally{target.PopClipRect();}
            }
            return target.Bitmap;
        }
    }
    internal sealed class HudDrawText : HudEmulator
    {
        string caption,fontName;
        Color ink,shadowInk;
        int fontSize,shadowWidth,shadowOpacity;
        WriteTextFormats format;
        internal HudDrawText(string text,Color color,Color shadow,string face,int size,int shadowSize,int shadowAlpha,WriteTextFormats flags)
        {
            SetText(text,color,shadow,face,size,shadowSize,shadowAlpha,flags);
            Draw+=(control,target,region,clear)=>{
                target.BeginText(fontName,fontSize,1,false,shadowWidth,shadowOpacity);
                target.WriteText(caption,ink,shadowInk,format,region);
                target.EndText();
            };
        }
        internal void SetText(string text,Color color,Color shadow,string face,int size,int shadowSize,int shadowAlpha,WriteTextFormats flags)
        {
            if(caption==text && ink==color && shadowInk==shadow && fontName==face
                && fontSize==size && shadowWidth==shadowSize && shadowOpacity==shadowAlpha && format==flags)return;
            caption=text;ink=color;shadowInk=shadow;fontName=face;
            fontSize=size;shadowWidth=shadowSize;shadowOpacity=shadowAlpha;format=flags;
            Invalidate();
        }
    }
}
