using System;
using System.Drawing;
using System.Reflection;
using VirindiViewService;
using VirindiViewService.Controls;

class HudsDrawingChecks
{
    const BindingFlags Hidden=BindingFlags.Static|BindingFlags.Instance|BindingFlags.NonPublic;
    static Bitmap Pixels(DxTexture t){return (Bitmap)typeof(DxTexture).GetField("Bitmap",Hidden).GetValue(t);}
    static void Require(bool value,string message){if(!value)throw new Exception(message);}
    [STAThread] static int Main()
    {
        using(var source=new DxTexture(new Size(4,2)))
        using(var target=new DxTexture(new Size(20,20)))
        {
            source.Fill(new Rectangle(2,0,2,2),Color.White);
            var transform=Microsoft.DirectX.Matrix.Translation(5,3,0);
            target.DrawTextureWithTransform(source,new Rectangle(2,0,2,2),transform,Color.Red.ToArgb());
            Require(Pixels(target).GetPixel(5,3).R>240&&Pixels(target).GetPixel(0,0).A==0,"Transformed tile lost its origin or crop");
            target.DrawLines(new[]{new Microsoft.DirectX.Vector2(0,4)},new[]{new Microsoft.DirectX.Vector2(6,4)},transform,new[]{Color.Lime},1);
            Require(Pixels(target).GetPixel(8,7).G>240,"Transformed map line missed its endpoints");
        }
        // Transparent color keys, non-square copies and clipping must survive
        // the same calls made by the original HSM/status HUDs.
        using(var source=new Bitmap(4,2))using(var target=new DxTexture(new Size(12,8)))
        {
            using(var g=Graphics.FromImage(source))g.Clear(Color.Magenta);source.SetPixel(1,0,Color.Red);
            target.Fill(new Rectangle(0,0,12,8),Color.Blue);
            target.DrawImage(source,new Rectangle(3,2,4,2),Color.Magenta);
            Require(Pixels(target).GetPixel(3,2).ToArgb()==Color.Blue.ToArgb(),"Color key became opaque");
            Require(Pixels(target).GetPixel(4,2).R>240,"Non-square bitmap changed size");
            target.PushClipRect(new Rectangle(0,0,2,2));target.Fill(new Rectangle(0,0,12,8),Color.Lime);target.PopClipRect();
            Require(Pixels(target).GetPixel(1,1).G==255&&Pixels(target).GetPixel(2,1).B==255,"Clip did not preserve adjacent pixels");
        }
        // A static texture authored before an asynchronous DAT reply must heal.
        Bitmap supplied=null;
        var portal=typeof(Service).GetField("PortalBitmap",Hidden);
        var revision=typeof(Service).GetField("PortalRevision",Hidden);
        portal.SetValue(null,(Func<int,Bitmap>)(id=>supplied));
        using(var cache=new DxTexture(new Size(4,2)))using(var target=new DxTexture(new Size(4,2)))
        {
            cache.DrawPortalImage(100683029,new Rectangle(0,0,4,2));
            target.DrawTexture(cache,new Rectangle(0,0,4,2));
            Require(Pixels(target).GetPixel(1,1).A==0,"Missing art should remain transparent");
            supplied=new Bitmap(4,2);using(var g=Graphics.FromImage(supplied))g.Clear(Color.Red);
            revision.SetValue(null,(int)revision.GetValue(null)+1);
            target.DrawTexture(cache,new Rectangle(0,0,4,2));
            Require(Pixels(target).GetPixel(1,1).R==255,"Cached HUD texture stayed blank after DAT art arrived");
        }
        supplied.Dispose();portal.SetValue(null,null);
        using(var source=new DxTexture(new Size(6,6)))using(var target=new DxTexture(new Size(6,6)))
        {
            var area=new Rectangle(0,0,6,6);
            source.Fill(area,Color.White);
            target.DrawTextureTinted(source,area,area,Color.Green.ToArgb());
            target.FlushSprite();
            Require(Pixels(target).GetPixel(3,3).ToArgb()==Color.Green.ToArgb(),"Tinted drawing discarded the supplied color");
            target.Clear();
            Require(Pixels(target).GetPixel(3,3).ToArgb()==Color.Black.ToArgb(),"Clear did not restore opaque black");
        }
        using(var view=new HudView("Drawing test",100,60,new ACImage(Color.Red)))
        {
            var layout=new HudFixedLayout();view.Controls.HeadControl=layout;
            var stack=new HudImageStack();
            var first=new Rectangle(2,2,10,10);
            stack.Add(first);stack.Add(new Rectangle(4,4,12,12));
            layout.AddControl(stack,new Rectangle(0,0,30,30));
            var layers=view.Controls.ChildrenOf(stack);
            Require(layers.Count==2,"Preconfigured stack layers were lost on attachment");
            var second=layers[1];
            stack.SetValue(0,"one",Color.White,Color.Black,"Arial",10,0,0,WriteTextFormats.None);
            Require(layers.Count==2&&layers[1]==second&&stack.GetControlRect(layers[0])==first,"Replacing a layer reordered the stack");
            var render=typeof(HudEmulator).GetMethod("Render",Hidden);
            var surfaceRevision=typeof(HudEmulator).GetField("Revision",Hidden);
            var original=layers[0];
            render.Invoke(original,new object[]{first});
            int firstRevision=(int)surfaceRevision.GetValue(original);
            stack.Clear();
            Require(layers.Count==0,"Cleared layers remained in the view");
            stack.Add(first,"one",Color.White,Color.Black,"Arial",10,0,0,WriteTextFormats.None);
            render.Invoke(layers[0],new object[]{first});
            Require(layers[0]==original && (int)surfaceRevision.GetValue(original)==firstRevision,"An unchanged status label was redrawn");
            stack.SetValue(0,"two",Color.Lime,Color.Black,"Arial",10,0,0,WriteTextFormats.None);
            render.Invoke(layers[0],new object[]{first});
            Require((int)surfaceRevision.GetValue(original)>firstRevision,"A changed status label retained stale pixels");
            var check=new HudCheckBox {Checked=true,UserChangeable=false};
            layout.AddControl(check,new Rectangle(0,0,20,10));
            typeof(HudCheckBox).GetMethod("Activate",Hidden).Invoke(check,null);
            Require(check.Checked,"Read-only checkbox accepted a click");
            check.Checked=false;
            Require(!check.Checked,"Read-only checkbox rejected a plugin update");
            var canvas=new HudEmulator();layout.AddControl(canvas,new Rectangle(20,10,40,20));
            canvas.Draw+=(c,t,region,clear)=>{Require(region==new Rectangle(20,10,40,20),"Draw callback lost view-relative coordinates");t.Fill(new Rectangle(21,11,2,2),Color.Red);};
            var bitmap=(Bitmap)typeof(HudEmulator).GetMethod("Render",Hidden).Invoke(canvas,new object[]{new Rectangle(20,10,40,20)});
            Require(bitmap.GetPixel(1,1).R==255&&bitmap.GetPixel(0,0).A==0,"Emulator translation/clipping changed");
            bool down=false,hit=false;
            canvas.MouseEvent+=(s,e)=>{if(e.EventType==ControlMouseEventArgs.MouseEventType.MouseDown)down=e.X==25&&e.Y==15&&canvas.HasFocus;
                if(e.EventType==ControlMouseEventArgs.MouseEventType.MouseHit)hit=e.InitialX==25&&e.InitialY==15;};
            canvas.MouseDown(new Point(25,15));canvas.MouseUp(new Point(26,16),new Point(25,15));
            Require(down&&hit,"Original emulator mouse coordinates/focus were lost");
        }
        var natural=Service.MeasureText("Status description",WriteTextFormats.None,"Times New Roman",12,400,false,0);
        var shadow=Service.MeasureText("Status description",WriteTextFormats.None,"Times New Roman",12,400,false,2);
        Require(shadow.Width==natural.Width+2&&shadow.Height==natural.Height+2,"Shadow argument treated as wrap width");
        Console.WriteLine("PASS: HUD pixel alpha/color key, clip, cached DAT art, view coordinates, pointer focus and text metrics.");return 0;
    }
}
