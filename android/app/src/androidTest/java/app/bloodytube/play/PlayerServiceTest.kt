package app.bloodytube.play

import android.content.ComponentName
import android.content.Context
import android.os.Handler
import android.os.HandlerThread
import android.support.v4.media.MediaBrowserCompat
import androidx.media3.common.MediaItem
import androidx.media3.common.util.UnstableApi
import androidx.media3.session.LibraryResult
import androidx.media3.session.MediaBrowser
import androidx.media3.session.SessionToken
import androidx.test.core.app.ApplicationProvider
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import app.bloodytube.data.Keep
import com.google.common.util.concurrent.SettableFuture
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import java.io.File
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference

/** What the car sees of the service, tried against the real Android framework. */
@RunWith(AndroidJUnit4::class)
@OptIn(UnstableApi::class)
class PlayerServiceTest {
    private val context: Context = ApplicationProvider.getApplicationContext()

    @Before
    fun seed() {
        val keep = JSONObject()
            .put("heard", JSONArray().put(track("h1", "Heard Song")))
            .put("liked_songs", JSONArray().put(track("s1", "Liked Song")))
            .put("watched", JSONArray().put(video("w1", "Video", "Watched Video")).put(video("ws", "Short", "Watched Short")))
            .put("liked_videos", JSONArray().put(video("v1", "Video", "Liked Video")).put(video("vs", "Short", "Liked Short")))
            .put("follows", JSONArray().put(video("UC1", "Channel", "Channel One")))
        File(context.filesDir, "keep.json").writeText(keep.toString())
        val saved = JSONArray()
            .put(saved("Music", "p2", "Pack Song Two", "Done", false))
            .put(saved("Music", "p1", "Pack Song One", "Done", false))
            .put(saved("Music", "d1", "Done Song", "Done", true))
            .put(saved("Music", "w9", "Waiting Song", "Waiting", true))
            .put(saved("Tube", "d2", "Done Video", "Done", false))
        File(context.filesDir, "saved.json").writeText(saved.toString())
        val packs = JSONArray()
            .put(pack("Music", "PL1", "Road Trip", listOf("p2", "p1")))
            .put(pack("Tube", "VL2", "Video List", listOf("d2")))
        File(context.filesDir, "packs.json").writeText(packs.toString())
        Keep.open(context)
        Saves.open(context)
    }

    @Test
    fun legacyBrowserSeesTheShelves() {
        val up = CountDownLatch(1)
        lateinit var browser: MediaBrowserCompat
        onMain {
            browser = MediaBrowserCompat(context, ComponentName(context, PlayerService::class.java), object : MediaBrowserCompat.ConnectionCallback() {
                override fun onConnected() { up.countDown() }
                override fun onConnectionFailed() { up.countDown() }
            }, null)
            browser.connect()
        }
        try {
            assertTrue("The legacy media browser did not connect", up.await(20, TimeUnit.SECONDS))
            assertTrue(browser.isConnected)
            assertEquals("root", browser.root)
            val top = legacyChildren(browser, "root")
            assertEquals(listOf("home", "liked", "library", "downloads", "lyrics", "videos"), top.map { it.mediaId })
            assertEquals(listOf("Home", "Liked songs", "Library", "Downloads", "Lyrics", "Videos"), top.map { it.description.title.toString() })
            assertEquals(listOf("all:liked", "shuffle:liked", "song:s1"), legacyChildren(browser, "liked").map { it.mediaId })
            val home = legacyChildren(browser, "home")
            assertEquals("listen", home.first().mediaId)
            assertEquals("Listen again", home.first().description.title.toString())
            assertEquals(listOf("all:listen", "shuffle:listen", "song:h1"), legacyChildren(browser, "listen").map { it.mediaId })
            assertEquals(listOf("all:downloads", "shuffle:downloads", "pack:PL1", "singles"), legacyChildren(browser, "downloads").map { it.mediaId })
            assertEquals(listOf("all:pack:PL1", "shuffle:pack:PL1", "song:p2", "song:p1"), legacyChildren(browser, "pack:PL1").map { it.mediaId })
            assertEquals(listOf("all:singles", "shuffle:singles", "song:d1"), legacyChildren(browser, "singles").map { it.mediaId })
            val videos = legacyChildren(browser, "videos")
            assertEquals(listOf("subs", "vidliked", "vidheard", "vdownloads"), videos.map { it.mediaId })
            assertEquals(listOf("channel:UC1"), legacyChildren(browser, "subs").map { it.mediaId })
            assertEquals(listOf("all:vidliked", "shuffle:vidliked", "video:v1"), legacyChildren(browser, "vidliked").map { it.mediaId })
            assertEquals(listOf("all:vidheard", "shuffle:vidheard", "video:w1"), legacyChildren(browser, "vidheard").map { it.mediaId })
            assertEquals(listOf("all:vdownloads", "shuffle:vdownloads", "vpack:VL2"), legacyChildren(browser, "vdownloads").map { it.mediaId })
            assertEquals(listOf("all:vpack:VL2", "shuffle:vpack:VL2", "video:d2"), legacyChildren(browser, "vpack:VL2").map { it.mediaId })
        } finally {
            onMain { browser.disconnect() }
        }
    }

    @Test
    fun mediaBrowserSeesTheShelves() {
        val thread = HandlerThread("library").apply { start() }
        val handler = Handler(thread.looper)
        val token = SessionToken(context, ComponentName(context, PlayerService::class.java))
        val browser = MediaBrowser.Builder(context, token).setApplicationLooper(thread.looper).buildAsync().get(20, TimeUnit.SECONDS)
        try {
            val root = on(handler) { browser.getLibraryRoot(null) }.get(20, TimeUnit.SECONDS)
            assertEquals(LibraryResult.RESULT_SUCCESS, root.resultCode)
            assertEquals("root", root.value?.mediaId)
            val top = mediaChildren(browser, handler, "root")
            assertEquals(listOf("home", "liked", "library", "downloads", "lyrics", "videos"), top.map { it.mediaId })
            assertEquals(listOf("Home", "Liked songs", "Library", "Downloads", "Lyrics", "Videos"), top.map { it.mediaMetadata.title.toString() })
            val liked = mediaChildren(browser, handler, "liked")
            assertEquals(listOf("all:liked", "shuffle:liked", "song:s1"), liked.map { it.mediaId })
            assertEquals("Play all", liked[0].mediaMetadata.title.toString())
            assertEquals("Shuffle", liked[1].mediaMetadata.title.toString())
            assertEquals("Liked Song", liked[2].mediaMetadata.title.toString())
            assertEquals("Artist", liked[2].mediaMetadata.artist.toString())
            val heard = on(handler) { browser.getItem("song:h1") }.get(20, TimeUnit.SECONDS)
            assertEquals(LibraryResult.RESULT_SUCCESS, heard.resultCode)
            assertEquals("Heard Song", heard.value?.mediaMetadata?.title.toString())
            val downloads = mediaChildren(browser, handler, "downloads")
            assertEquals(listOf("all:downloads", "shuffle:downloads", "pack:PL1", "singles"), downloads.map { it.mediaId })
            assertEquals("Play all", downloads[0].mediaMetadata.title.toString())
            assertEquals("3 songs", downloads[0].mediaMetadata.subtitle.toString())
            assertEquals("Road Trip", downloads[2].mediaMetadata.title.toString())
            assertEquals("Maker • 2 songs", downloads[2].mediaMetadata.subtitle.toString())
            assertEquals("Single songs", downloads[3].mediaMetadata.title.toString())
            val pack = mediaChildren(browser, handler, "pack:PL1")
            assertEquals(listOf("all:pack:PL1", "shuffle:pack:PL1", "song:p2", "song:p1"), pack.map { it.mediaId })
            assertEquals("Pack Song Two", pack[2].mediaMetadata.title.toString())
            val history = mediaChildren(browser, handler, "vidheard")
            assertEquals(listOf("all:vidheard", "shuffle:vidheard", "video:w1"), history.map { it.mediaId })
            val shuffle = on(handler) { browser.getItem("shuffle:liked") }.get(20, TimeUnit.SECONDS)
            assertEquals(LibraryResult.RESULT_SUCCESS, shuffle.resultCode)
            assertEquals("1 song", shuffle.value?.mediaMetadata?.subtitle.toString())
        } finally {
            on(handler) { browser.release() }
            thread.quitSafely()
        }
    }

    private fun legacyChildren(browser: MediaBrowserCompat, id: String): List<MediaBrowserCompat.MediaItem> {
        val done = CountDownLatch(1)
        val got = AtomicReference<List<MediaBrowserCompat.MediaItem>>()
        val back = object : MediaBrowserCompat.SubscriptionCallback() {
            override fun onChildrenLoaded(parentId: String, children: List<MediaBrowserCompat.MediaItem>) { got.set(children); done.countDown() }
            override fun onError(parentId: String) { done.countDown() }
        }
        onMain { browser.subscribe(id, back) }
        assertTrue("No children for $id", done.await(20, TimeUnit.SECONDS))
        return got.get() ?: throw AssertionError("No children for $id")
    }

    private fun mediaChildren(browser: MediaBrowser, handler: Handler, id: String): List<MediaItem> {
        val result = on(handler) { browser.getChildren(id, 0, 100, null) }.get(20, TimeUnit.SECONDS)
        assertEquals(LibraryResult.RESULT_SUCCESS, result.resultCode)
        return result.value ?: throw AssertionError("No children for $id")
    }

    private fun onMain(work: () -> Unit) = InstrumentationRegistry.getInstrumentation().runOnMainSync(work)

    private fun <T> on(handler: Handler, work: () -> T): T {
        val done = SettableFuture.create<T>()
        handler.post { runCatching(work).onSuccess { done.set(it) }.onFailure { done.setException(it) } }
        return done.get(20, TimeUnit.SECONDS)
    }

    private fun track(id: String, title: String) = JSONObject().put("id", id).put("title", title).put("artist", "Artist").put("album", "Album").put("duration_ms", 123000)

    private fun video(id: String, kind: String, title: String) =
        JSONObject().put("id", id).put("kind", kind).put("title", title).put("by", "Maker").put("art", "https://i.ytimg.com/vi/$id/hq720.jpg")

    private fun saved(side: String, id: String, title: String, step: String, own: Boolean) =
        JSONObject().put("side", side).put("id", id).put("title", title).put("by", "Maker").put("step", step).put("ms", 61000).put("own", own)

    private fun pack(side: String, id: String, title: String, holds: List<String>) =
        JSONObject().put("side", side).put("id", id).put("title", title).put("by", "Maker").put("holds", JSONArray(holds))
}
