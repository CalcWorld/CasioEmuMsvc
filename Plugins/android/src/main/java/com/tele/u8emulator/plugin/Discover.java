package com.tele.u8emulator.plugin;

import android.app.Activity;
import android.os.Bundle;

/** A discovery component, not a separate emulator or a running service. */
public final class Discover extends Activity {
    @Override protected void onCreate(Bundle state){super.onCreate(state);finish();}
}
