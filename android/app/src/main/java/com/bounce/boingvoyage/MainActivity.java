package com.bounce.boingvoyage;

import android.content.res.AssetManager;
import android.os.Bundle;
import android.util.Log;
import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

public class MainActivity extends SDLActivity {
    private static final String TAG = "BounceBoingVoyage";
    private static final String ASSET_STAMP = "v11";

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL3", "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        extractAssetsIfNeeded();
        super.onCreate(savedInstanceState);
    }

    private void extractAssetsIfNeeded() {
        File root = getFilesDir();
        File stamp = new File(root, ".assets_" + ASSET_STAMP);
        if (stamp.exists()) {
            return;
        }
        try {
            copyAssetDir(getAssets(), "game_data", root);
            try (FileOutputStream fos = new FileOutputStream(stamp)) {
                fos.write(ASSET_STAMP.getBytes());
            }
            Log.i(TAG, "Extracted game_data into " + root.getAbsolutePath());
        } catch (IOException e) {
            Log.e(TAG, "Failed to extract game_data", e);
        }
    }

    private void copyAssetDir(AssetManager am, String assetPath, File dstDir) throws IOException {
        String[] list = am.list(assetPath);
        if (list == null || list.length == 0) {
            // File
            File parent = dstDir.getParentFile();
            if (parent != null && !parent.exists()) {
                parent.mkdirs();
            }
            try (InputStream in = am.open(assetPath);
                 FileOutputStream out = new FileOutputStream(dstDir)) {
                byte[] buf = new byte[16384];
                int n;
                while ((n = in.read(buf)) > 0) {
                    out.write(buf, 0, n);
                }
            }
            return;
        }
        if (!dstDir.exists()) {
            dstDir.mkdirs();
        }
        for (String name : list) {
            String childAsset = assetPath + "/" + name;
            File childDst = new File(dstDir, name);
            copyAssetDir(am, childAsset, childDst);
        }
    }
}
