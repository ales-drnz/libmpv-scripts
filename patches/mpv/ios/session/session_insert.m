/* MAK_IOS_SESSION_ACTIVE_V1 ─── when the audio session of the app is active.
 * mpv activated it as the output opened, and a file opened paused silenced
 * the other apps. Mono and stereo activate it as the sound starts. The other
 * files still do so as the output opens: how many channels the route has, and
 * which, is only known with the session active.
 *
 * Every start activates it, since an interruption (a call, an alarm) leaves it
 * inactive; on an active one that does nothing. The system may refuse, during a
 * call. Then the output may give no sound and ask for none: the player stands
 * where it is, not paused, and the next start (a pause and play, a seek) tries
 * again. The output deactivates it only if it activated it, or closing one that
 * never played would stop the sound of the rest of the app. */
struct mak_session {
    int channels; // of the file
    bool active;  // activated here
};

static void mak_session_activate(struct ao *ao, struct mak_session *s)
{
    AVAudioSession *session = AVAudioSession.sharedInstance;
    NSError *error = nil;

    if (![session setActive:YES error:&error]) {
        MP_ERR(ao, "the system refused to activate the audio session: %s\n",
               error ? error.localizedDescription.UTF8String : "no reason given");
        return;
    }
    if (!s->active) {
        NSInteger max = session.maximumOutputNumberOfChannels;
        [session setPreferredOutputNumberOfChannels:MIN(max, s->channels) error:nil];
    }
    s->active = true;
}

// As the output opens.
static void mak_session_open(struct ao *ao, struct mak_session *s)
{
    s->channels = ao->channels.num;
    if (s->channels > 2)
        mak_session_activate(ao, s);
}

static void mak_session_close(struct mak_session *s)
{
    if (s->active) {
        [AVAudioSession.sharedInstance
            setActive:NO
            withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation
            error:nil];
    }
    s->active = false;
}

