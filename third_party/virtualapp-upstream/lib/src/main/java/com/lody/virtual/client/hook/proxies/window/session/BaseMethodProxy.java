package com.lody.virtual.client.hook.proxies.window.session;

import android.annotation.SuppressLint;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.text.TextUtils;
import android.util.Log;
import android.view.View;
import android.view.ViewParent;
import android.view.WindowInsets;
import android.view.WindowManager;

import com.lody.virtual.client.core.VirtualCore;
import com.lody.virtual.client.hook.base.StaticMethodProxy;
import com.lody.virtual.helper.utils.ArrayUtils;
import com.xdja.zs.VAppPermissionManager;
import com.xdja.zs.VWaterMarkManager;
import com.xdja.zs.MobileInfoUtil;
import com.xdja.zs.WaterMarkInfo;


import java.lang.ref.WeakReference;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;

/**
 * @author Lody
 */

class Relayout extends BaseMethodProxy{

    static final String TAG = Relayout.class.getName();

    private String mImei = "";
    private String mIconPath = "";
    private List<String> infos = new ArrayList<>();
    private int textColor = Color.parseColor("#AEAEAE");
    private float textSize = 72;  //20 24 26sp 60 72 78;
    private int textAlpha = 70;
    private float distance = 35;
    private int roate = -30;

    public Relayout(String name) {
        super(name);
    }

    private void updateContent(){

//取消默认水印设置，完全依赖上层设置，包括默认值。不设置不显示。
//        mImei = MobileInfoUtil.getIMEI(VirtualCore.get().getContext());
//        infos.clear();
//        if(null==mImei||"".equals(mImei))
//            mImei = "安全模式";
//        infos.add(mImei);

        WaterMarkInfo waterMark = VWaterMarkManager.get().getWaterMark();
        if (waterMark == null || TextUtils.isEmpty(waterMark.getWaterMarkContent())) {
            Log.e(TAG,"WaterMarkInfo is Null!");
            return;
        }else if(waterMark.getTextSize()==0.0){
            Log.e(TAG,"TextSize is 0!");
            return;
        }else if(TextUtils.isEmpty(waterMark.getTextColor())){
            Log.e(TAG,"TextColor is Null!");
            return;
        }else if(waterMark.getTextAlpha()==0.0){
            Log.e(TAG,"TextAlpha is 0!");
            return;
        }

        String waterInfo = waterMark.getWaterMarkContent();
        textColor = Color.parseColor(waterMark.getTextColor());
        textSize = waterMark.getTextSize();
        textAlpha = (int) (waterMark.getTextAlpha() * 255f);
        distance = waterMark.getDistance();
        roate = waterMark.getRotate();

        infos.clear();
        String content[] = waterInfo.split(",");
        for (String c : content){
            Log.e(TAG,"connect "+c);
            if("T".equals(c)){
                @SuppressLint("SimpleDateFormat")
                SimpleDateFormat df = new SimpleDateFormat("yyyy/MM/dd HH:mm:ss");
                infos.add(df.format(new Date()));
            } else {
                infos.add(c);
            }
        }
    }
    @Override
    public boolean beforeCall(Object who, Method method, Object... args) {
        // 跳过上游残留的企业水印配置查询，仅保留 BaseMethodProxy 的包名与 FLAG_SECURE 修正。
        return super.beforeCall(who, method, args);
    }

    @SuppressLint("NewApi")
    @Override
    public Object call(Object who, Method method, Object... args) throws Throwable {
        // 禁用上游残留的全屏水印 Bitmap 绘制，避免 Android 15 每次 relayout 分配巨型 ARGB_8888
        // 图层并强改游戏 DecorView.foreground，引发渲染抖动或 Surface 异常。
        return super.call(who, method, args);
    }

    /*
    适配水印纵向偏移
     */
    public Bitmap drawDestBitmap(Bitmap src,int top,int width,int height){
        Bitmap mDestBitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(mDestBitmap);
        Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        paint.setAntiAlias(true);
        Rect mTopSrcRect = new Rect(0, 0, width, height);
        Rect mTopDestRect = new Rect(0, 0, width, height);
        canvas.drawBitmap(src, mTopSrcRect, mTopDestRect, paint);
        return mDestBitmap;
    }

    private void drawWaterMark(Canvas canvas, int width, int height) {

        Log.e(TAG,"drawWaterMark");
        Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
//        paint.setStyle(Paint.Style.STROKE);
//        paint.setStrokeWidth(1);
        paint.setFakeBoldText(false);
        paint.setColor(textColor);
        paint.setAntiAlias(true);
        paint.setAlpha(textAlpha);
        paint.setTextSize(textSize);
        canvas.rotate(roate);
        float textWidth = 0;
        for (String s:infos) {
            if (TextUtils.isEmpty(s)) {
                continue;
            }
            float w = paint.measureText(s);
            textWidth = w>textWidth?w:textWidth;
        }
        Paint.FontMetrics fm = paint.getFontMetrics();
        //文字基准线的下部距离-文字基准线的上部距离 = 文字高度
        float textHeight =  fm.descent - fm.ascent;
        int index1 = 0;
        for (int positionY = 0; positionY <= height * 2; positionY += height / 4) {
            //旋转后每行会有空白开头;避免对齐
            float fromX = -(index1++ % 2)*(width/3);
            fromX -= (float) (Math.tan(roate)*positionY);
            for (float positionX = fromX; positionX < width*2; positionX += (textWidth+distance)) {
                int _positionY = positionY;
                for (String s:infos) {
                    if(TextUtils.isEmpty(s)){
                        continue;
                    }
                    canvas.drawText(s, positionX, _positionY, paint);
                    _positionY += textHeight+5;
                }
            }
        }
        canvas.save();
    }
}

/*package*/ class BaseMethodProxy extends StaticMethodProxy {

    /** Limbus 游戏包名，仅用于限制窗口策略修正范围。 */
    private static final String LIMBUS_PACKAGE_NAME = "com.ProjectMoon.LimbusCompany";

    public BaseMethodProxy(String name) {
        super(name);
    }

    private boolean mDrawOverlays = false;

    protected boolean isDrawOverlays(){
        return mDrawOverlays;
    }

    @SuppressLint("SwitchIntDef")
    @Override
    public boolean beforeCall(Object who, Method method, Object... args){
        mDrawOverlays = false;
        int index = ArrayUtils.indexOfFirst(args, WindowManager.LayoutParams.class);
        if (index != -1) {
            WindowManager.LayoutParams attrs = (WindowManager.LayoutParams) args[index];
            if (attrs != null) {
                if (LIMBUS_PACKAGE_NAME.equals(getAppPkg())
                        && (attrs.flags & WindowManager.LayoutParams.FLAG_SECURE) != 0) {
                    // Unity 可能在 Activity 恢复后再次提交窗口参数；必须在 add/relayout
                    // 到达系统服务前移除安全位，否则系统截图仍会得到黑屏或禁止提示。
                    attrs.flags &= ~WindowManager.LayoutParams.FLAG_SECURE;
                    Log.i("LimbusVA", "Removed Limbus FLAG_SECURE from window call="
                            + method.getName());
                }
                attrs.packageName = getHostPkg();
                switch (attrs.type) {
                    case WindowManager.LayoutParams.TYPE_PHONE:
                    case WindowManager.LayoutParams.TYPE_PRIORITY_PHONE:
                    case WindowManager.LayoutParams.TYPE_SYSTEM_ALERT:
                    case WindowManager.LayoutParams.TYPE_SYSTEM_ERROR:
                    case WindowManager.LayoutParams.TYPE_SYSTEM_OVERLAY:
                    case WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY:
                        mDrawOverlays = true;
                        break;
                    default:
                        break;
                }
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    if (VirtualCore.get().getTargetSdkVersion() >= Build.VERSION_CODES.O) {
                        //
                        if(mDrawOverlays){
                            attrs.type = WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY;
                        }
                    }
                }
            }
        }
        return true;
    }
}
