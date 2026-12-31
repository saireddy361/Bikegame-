package com.epicgames.unreal;

import android.app.*;
import android.content.*;
import android.graphics.*;
import android.media.*;
import android.media.session.MediaController;
import android.media.session.MediaSessionManager;
import android.media.session.PlaybackState;
import android.os.*;
import android.provider.Settings;
import android.text.TextUtils;
import android.view.*;
import android.widget.*;
import java.util.Locale;

// Activity main thread only. We never receive or cache music audio.
final class RideApple {
    static final String PACKAGE="com.apple.android.music";
    final RideDeck d;
    final Activity a;
    final ComponentName listener;
    final MediaSessionManager manager;
    final Handler handler=new Handler(Looper.getMainLooper());
    boolean selected,allowed,seeking;
    private MediaController controller;
    private MediaMetadata meta;
    private PlaybackState state;
    private long duration,refreshAt;
    private String lastHud="";
    TextView name,byline,clock,notice;
    ImageView cover;
    SeekBar progress;
    Button previous,toggle,next,down,up,permission;
    LinearLayout mini;
    TextView smallTitle,smallArtist;
    ImageView smallCover;
    ProgressBar smallProgress;

    RideApple(RideDeck deck){
        d=deck;a=d.a;
        listener=new ComponentName(a,RideListener.class);
        manager=a.getSystemService(MediaSessionManager.class);
        selected=!d.local && d.prefs.getBoolean("apple",false);
    }
    boolean granted(){
        try{
            if(Build.VERSION.SDK_INT>=27)
                return a.getSystemService(NotificationManager.class).isNotificationListenerAccessGranted(listener);
            String enabled=Settings.Secure.getString(a.getContentResolver(),"enabled_notification_listeners");
            if(enabled!=null)for(String token:enabled.split(":"))
                if(listener.equals(ComponentName.unflattenFromString(token)))return true;
        }catch(SecurityException ignored){}
        return false;
    }
    void settings(){
        try{a.startActivity(new Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS));}
        catch(ActivityNotFoundException ex){d.say("Open Notification access in Android settings");}
    }
    void enable(){
        d.stopSong();d.local=false;selected=true;
        d.prefs.edit().putBoolean("apple",true).apply();d.save();resume();
    }
    void disable(){
        if(!selected)return;
        selected=false;d.prefs.edit().putBoolean("apple",false).apply();
        suspend();clearPanel();
    }
    void resume(){
        if(!selected||d.closed||d.paused)return;
        handler.removeCallbacks(pulse);
        refreshAt=0;lastHud="";pulse.run();
    }
    void suspend(){
        handler.removeCallbacks(pulse);
        detach();
        if(mini!=null){
            if(mini.getParent() instanceof ViewGroup)((ViewGroup)mini.getParent()).removeView(mini);
            mini=null;smallCover=null;smallTitle=null;smallArtist=null;smallProgress=null;
        }
        if(cover!=null)cover.setImageDrawable(null);
    }
    void detach(){
        if(controller!=null)controller.unregisterCallback(changes);
        controller=null;meta=null;state=null;duration=0;
    }
    private final MediaController.Callback changes=new MediaController.Callback(){
        @Override public void onSessionDestroyed(){detach();refreshAt=0;render();}
        @Override public void onMetadataChanged(MediaMetadata m){meta=m;render();}
        @Override public void onPlaybackStateChanged(PlaybackState p){state=p;render();}
    };
    private final Runnable pulse=new Runnable(){
        public void run(){
            if(!selected||d.closed||d.paused)return;
            long time=SystemClock.elapsedRealtime();
            if(time>=refreshAt){
                refreshAt=time+2500;
                connect();
            }
            tick();
            handler.postDelayed(this,500);
        }
    };
    void connect(){
        allowed=granted();
        MediaController found=null;
        try{
            if(allowed && manager!=null){
                for(MediaController c:manager.getActiveSessions(listener)){
                    if(!PACKAGE.equals(c.getPackageName()))continue;
                    if(found==null)found=c;
                    PlaybackState p=c.getPlaybackState();
                    if(p!=null && p.getState()==PlaybackState.STATE_PLAYING){found=c;break;}
                }
            }
            if(found==null)detach();
            else if(controller==null||!controller.getSessionToken().equals(found.getSessionToken())){
                detach();controller=found;controller.registerCallback(changes,handler);
                meta=controller.getMetadata();state=controller.getPlaybackState();
            }
        }catch(SecurityException e){allowed=false;detach();}
        render();
    }
    boolean playing(){return state!=null && state.getState()==PlaybackState.STATE_PLAYING;}
    boolean supports(long mask){return state!=null && (state.getActions()&mask)!=0;}
    void transport(int key){
        if(controller==null){if(d.dialog==null||!d.dialog.isShowing())d.open(4);else d.say("Start a song in Apple Music first");return;}
        try{
            MediaController.TransportControls t=controller.getTransportControls();
            if(key==0 && supports(PlaybackState.ACTION_SKIP_TO_PREVIOUS))t.skipToPrevious();
            else if(key==2 && supports(PlaybackState.ACTION_SKIP_TO_NEXT))t.skipToNext();
            else if(key==1 && playing() && supports(PlaybackState.ACTION_PAUSE|PlaybackState.ACTION_PLAY_PAUSE))t.pause();
            else if(key==1 && !playing() && supports(PlaybackState.ACTION_PLAY|PlaybackState.ACTION_PLAY_PAUSE))t.play();
            else d.say("Unavailable for this track");
        }catch(SecurityException e){detach();render();}
    }
    void adjust(int direction){
        if(controller==null)return;
        try{controller.adjustVolume(direction,AudioManager.FLAG_SHOW_UI);}
        catch(SecurityException e){d.say("Use the phone volume buttons");}
    }
    TextView line(LinearLayout box,int size,int color){
        TextView t=new TextView(a);t.setSingleLine();t.setEllipsize(TextUtils.TruncateAt.END);
        t.setTextSize(size);t.setTextColor(color);box.addView(t,-1,-2);return t;
    }
    ImageView artwork(LinearLayout row,int size){
        ImageView img=new ImageView(a);img.setBackgroundColor(0xff63213b);
        img.setScaleType(ImageView.ScaleType.CENTER_CROP);
        img.setContentDescription("Apple Music album artwork");
        LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(d.dp(size),d.dp(size));
        p.rightMargin=d.dp(10);row.addView(img,p);return img;
    }
    LinearLayout stack(LinearLayout row){
        LinearLayout col=new LinearLayout(a);col.setOrientation(LinearLayout.VERTICAL);
        row.addView(col,new LinearLayout.LayoutParams(0,-2,1));return col;
    }
    // A non-interactive overlay in the upper left leaves the riding touch zones available.
    void mount(){
        if(mini!=null)return;
        mini=new LinearLayout(a);mini.setBackgroundColor(0xe5141723);
        int pad=d.dp(5);mini.setPadding(pad,pad,pad,pad);
        smallCover=artwork(mini,38);
        LinearLayout text=stack(mini);
        smallTitle=line(text,12,Color.WHITE);smallArtist=line(text,10,0xffffb5c7);
        smallProgress=new ProgressBar(a,null,android.R.attr.progressBarStyleHorizontal);
        smallProgress.setMax(1000);smallProgress.setProgressTintList(android.content.res.ColorStateList.valueOf(0xffff4269));
        text.addView(smallProgress,-1,d.dp(6));
        View root=a.getWindow().getDecorView();
        int width=root.getWidth()>0?root.getWidth():a.getResources().getDisplayMetrics().widthPixels;
        int height=root.getHeight()>0?root.getHeight():a.getResources().getDisplayMetrics().heightPixels;
        FrameLayout.LayoutParams lp=new FrameLayout.LayoutParams((int)(width*.245f),-2,Gravity.TOP|Gravity.LEFT);
        lp.leftMargin=(int)(width*.015f);lp.topMargin=(int)(height*.16f);
        a.addContentView(mini,lp);
    }
    void build(){
        LinearLayout row=d.row();row.setPadding(d.dp(6),d.dp(6),d.dp(6),0);
        cover=artwork(row,68);
        LinearLayout text=stack(row);
        name=line(text,18,Color.WHITE);byline=line(text,14,0xffb5ceda);clock=line(text,12,0xffff9ab4);
        progress=new SeekBar(a);progress.setMax(1000);progress.setContentDescription("Track position");
        d.body.addView(progress,-1,d.dp(36));
        progress.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){
            public void onStartTrackingTouch(SeekBar b){seeking=true;}
            public void onProgressChanged(SeekBar b,int n,boolean user){
                if(user && clock!=null)clock.setText(format(duration*n/1000)+" / "+format(duration));
            }
            public void onStopTrackingTouch(SeekBar b){
                seeking=false;
                if(controller!=null && supports(PlaybackState.ACTION_SEEK_TO)){
                    try{controller.getTransportControls().seekTo(duration*b.getProgress()/1000);}
                    catch(SecurityException e){detach();render();}
                }
            }
        });
        row=d.row();
        down=d.btn(row,"Vol −",()->adjust(AudioManager.ADJUST_LOWER));
        previous=d.btn(row,"Previous",()->transport(0));
        toggle=d.btn(row,"Play",()->transport(1));toggle.setBackgroundColor(0xffbe2446);
        next=d.btn(row,"Next",()->transport(2));
        up=d.btn(row,"Vol +",()->adjust(AudioManager.ADJUST_RAISE));
        notice=d.label("");
        row=d.row();d.btn(row,"Open Apple Music",()->d.app(PACKAGE));
        permission=d.btn(row,"Notification access",this::settings);
        d.btn(row,"Refresh",this::connect);
        render();
    }
    void clearPanel(){
        seeking=false;cover=null;progress=null;name=null;byline=null;clock=null;notice=null;
        previous=toggle=next=up=down=permission=null;
    }
    void enabled(Button b,boolean yes){b.setEnabled(yes);b.setAlpha(yes?1f:.38f);}
    void setArt(ImageView img,Bitmap bitmap){
        if(bitmap!=null && !bitmap.isRecycled() && bitmap.getByteCount()<16000000)img.setImageBitmap(bitmap);
        else img.setImageResource(android.R.drawable.ic_media_play);
    }
    void render(){
        if(!selected||d.closed||d.paused)return;
        android.media.MediaDescription info=meta==null?null:meta.getDescription();
        String song=info==null||TextUtils.isEmpty(info.getTitle())?"Apple Music":info.getTitle().toString();
        String artist=info==null||info.getSubtitle()==null?"":info.getSubtitle().toString();
        String album=meta==null?null:meta.getString(MediaMetadata.METADATA_KEY_ALBUM);
        Bitmap art=info==null?null:info.getIconBitmap();
        duration=meta==null?0:Math.max(0,Math.min(86400000L,meta.getLong(MediaMetadata.METADATA_KEY_DURATION)));
        if(!lastHud.equals(song)){lastHud=song;d.messages.offer("T:"+song);}
        if(controller!=null){
            mount();mini.setVisibility(View.VISIBLE);smallTitle.setText(song);
            smallArtist.setText((playing()?"":"Paused • ")+artist);setArt(smallCover,art);
        }else if(mini!=null){mini.setVisibility(View.GONE);smallCover.setImageDrawable(null);}
        if(name==null)return;
        name.setText(song);byline.setText(artist+(TextUtils.isEmpty(album)?"":"  •  "+album));
        setArt(cover,art);
        toggle.setText(playing()?"Pause":"Play");
        enabled(toggle,supports(PlaybackState.ACTION_PLAY_PAUSE|(playing()?PlaybackState.ACTION_PAUSE:PlaybackState.ACTION_PLAY)));
        enabled(previous,supports(PlaybackState.ACTION_SKIP_TO_PREVIOUS));
        enabled(next,supports(PlaybackState.ACTION_SKIP_TO_NEXT));
        enabled(up,controller!=null);enabled(down,controller!=null);
        progress.setEnabled(duration>0 && supports(PlaybackState.ACTION_SEEK_TO));
        permission.setText(allowed?"Manage access":"Enable access");
        notice.setText(!allowed?"Optional: allow Summit notification access to find Apple Music. Android grants broad notification access. Summit uses only session controls and track details.":controller==null?"Start playback in Apple Music, then return here.":"Apple Music connected  •  Volume changes the active output.");
        tick();
    }
    static String format(long ms){return String.format(Locale.US,"%d:%02d",ms/60000,(ms/1000)%60);}
    void tick(){
        long position=state==null?-1:state.getPosition();
        if(position>=0 && playing() && state.getLastPositionUpdateTime()>0)
            position+=(long)((SystemClock.elapsedRealtime()-state.getLastPositionUpdateTime())*state.getPlaybackSpeed());
        boolean known=position>=0 && duration>0;
        position=Math.max(0,Math.min(position,duration));
        int percent=known?(int)(1000*position/duration):0;
        if(smallProgress!=null)smallProgress.setProgress(percent);
        if(progress!=null && !seeking){
            progress.setProgress(percent);
            clock.setText(known?format(position)+" / "+format(duration):"Apple Music");
        }
    }
}
