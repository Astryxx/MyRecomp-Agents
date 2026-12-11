package io.github.astryxx.myrecompagents;

import org.libsdl.app.SDLActivity;

/**
 * The app's activity. SDLActivity loads the libraries in this order and then calls SDL_main in
 * the last one: libmain.so, the runtime. libmain.so loads DXVK and vkd3d by itself.
 */
public class MainActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    /** The file name for the next save dialog (kernel/host.cpp calls this through JNI). */
    private static volatile String sSaveName;

    public void setSaveFileName(String name) {
        sSaveName = name;
    }

    /**
     * Gives Android's save dialog its suggested file name. SDL opens the dialog with
     * startActivityForResult, and SDL 3.4 sets no file name.
     */
    @Override
    public void startActivityForResult(android.content.Intent intent, int requestCode) {
        String name = sSaveName;
        if (name != null && android.content.Intent.ACTION_CREATE_DOCUMENT.equals(intent.getAction())) {
            intent.putExtra(android.content.Intent.EXTRA_TITLE, name);
            sSaveName = null;
        }
        super.startActivityForResult(intent, requestCode);
    }

    /**
     * Ends the process when the activity finishes. The game's threads keep the process alive after
     * SDL_main returns, and SDLActivity ends a second onCreate in the same process, so the player
     * would need two taps to start the app again. killProcess ends the process at once; System.exit
     * would run the C++ static destructors while the game's threads still run, and a crash there
     * would mark this run as failed.
     */
    @Override
    protected void onDestroy() {
        super.onDestroy();
        if (isFinishing()) {
            android.os.Process.killProcess(android.os.Process.myPid());
        }
    }
}
