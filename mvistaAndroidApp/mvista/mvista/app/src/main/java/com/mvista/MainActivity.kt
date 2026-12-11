package com.mvista

import android.Manifest
import android.app.Activity
import android.bluetooth.BluetoothAdapter
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.location.Location
import android.location.LocationListener
import android.location.LocationManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.Settings
import android.util.Log
import android.view.Gravity
import android.view.View
import android.view.WindowManager
import android.widget.FrameLayout
import androidx.core.app.ActivityCompat
import androidx.core.location.LocationManagerCompat
import com.mvista.bluetooth.BleManager
import com.mvista.bluetooth.GattClient
import com.mvista.bluetooth.NavStatus
import com.mvista.bluetooth.NavigationUpdate
import com.mvista.bluetooth.VehicleData
import com.mvista.bluetooth.VehicleDataTracker
import com.mvista.bluetooth.VehicleLink
import com.mvista.nav.GeoPoint
import com.mvista.nav.LocationSelector
import com.mvista.nav.NavigationBleSender
import com.mvista.nav.NavigationController
import com.mvista.nav.Place
import com.mvista.nav.Route
import com.mvista.nav.RoutePlanner
import com.mvista.ui.BottomInfoBar
import com.mvista.ui.ConnectView
import com.mvista.ui.DestinationView
import com.mvista.ui.Ui
import org.maplibre.android.MapLibre
import org.maplibre.android.annotations.Marker
import org.maplibre.android.annotations.MarkerOptions
import org.maplibre.android.annotations.Polygon
import org.maplibre.android.annotations.PolygonOptions
import org.maplibre.android.annotations.Polyline
import org.maplibre.android.annotations.PolylineOptions
import org.maplibre.android.camera.CameraUpdateFactory
import org.maplibre.android.geometry.LatLng
import org.maplibre.android.maps.MapLibreMap
import org.maplibre.android.maps.MapView
import org.maplibre.android.maps.Style
import java.net.HttpURLConnection
import java.net.SocketTimeoutException
import java.net.URL
import java.net.UnknownHostException
import java.util.concurrent.Executors
import kotlin.math.ln
import kotlin.math.max

/**
 * MVISTA phone app. Three screens in one Activity:
 *   1. CONNECT     - scan for "MVistaPi", connect, verify the vehicle-data subscription
 *   2. DESTINATION - "Where would you like to go?" (search, route planning, GPS status)
 *   3. MAP         - map + route + persistent bottom bar (fuel | battery | turn-by-turn)
 *
 * All state lives on the main thread. Network calls run on a single worker thread and post results back.
 * The BLE connection is kept across onPause (screen off / app switched) and only released in onDestroy.
 * LIMITATION: there is no foreground service. While the app is in the background Android throttles/stops location
 * delivery, so turn-by-turn updates pause until the app is in front again (the screen is kept on while navigating).
 */
class MainActivity : Activity() {

    private enum class Screen { CONNECT, DESTINATION, MAP }
    private enum class LocationProblem { NONE, NO_PERMISSION, SERVICES_OFF }

    private companion object {
        const val TAG = "MVISTA"
        const val REQ_BLE = 200
        const val REQ_LOCATION = 100
        const val REQ_ENABLE_BT = 201
        const val STYLE_URL = "https://tiles.openfreemap.org/styles/liberty"
        const val ARRIVAL_IDLE_DELAY_MS = 20_000L
        const val NO_FIX_NOTICE_MS = 20_000L
        const val SCAN_FILTERED_MS = 10_000L
        const val SCAN_TOTAL_MS = 25_000L
        const val MAX_FIX_AGE_MS = 30_000L
        const val CONE_MIN_INTERVAL_MS = 100L
    }

    // ---- views
    private lateinit var mapView: MapView
    private lateinit var connectView: ConnectView
    private lateinit var destinationView: DestinationView
    private lateinit var mapOverlay: FrameLayout
    private lateinit var bottomBar: BottomInfoBar
    private lateinit var overviewButton: android.widget.Button

    // ---- BLE
    private lateinit var bleManager: BleManager
    private lateinit var gattClient: GattClient
    private val tracker = VehicleDataTracker()
    private lateinit var sender: NavigationBleSender
    private var scanFoundAny = false
    private var linkState = GattClient.State.IDLE
    private var linkDetail = ""

    // ---- location / sensors
    private lateinit var locationManager: LocationManager
    private lateinit var sensorManager: SensorManager
    private var rotationSensor: Sensor? = null
    private var lastBearing = 0f
    private var lastConeMs = 0L
    private var currentLocation: Location? = null
    private var locationProblem = LocationProblem.NONE
    private var approximateOnly = false

    // ---- map
    private var map: MapLibreMap? = null
    private var styleLoaded = false
    private var locationMarker: Marker? = null
    private var destinationMarker: Marker? = null
    private var directionCone: Polygon? = null
    private var routeLine: Polyline? = null
    private var followUser = true

    // ---- navigation
    private var screen = Screen.CONNECT
    private var route: Route? = null
    private var controller: NavigationController? = null
    private var lastNav: NavigationUpdate? = null
    private var pendingPlace: Place? = null
    private var routing = false
    private var requestId = 0
    private var arrivalScheduled = false

    private val handler = Handler(Looper.getMainLooper())
    private val executor = Executors.newSingleThreadExecutor()

    private val scanFallback = Runnable { onScanFilteredTimeout() }
    private val scanEnd = Runnable { onScanEnd() }
    private val noFixNotice = Runnable { onNoFixNotice() }
    private val endAfterArrival = Runnable { endNavigation() }
    private val ticker = object : Runnable {
        override fun run() {
            sender.flush()
            refreshBar()
            handler.postDelayed(this, 1000)
        }
    }

    // =================================================================================== lifecycle

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        MapLibre.getInstance(this)

        sensorManager = getSystemService(SENSOR_SERVICE) as SensorManager
        rotationSensor = sensorManager.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR)
        locationManager = getSystemService(LOCATION_SERVICE) as LocationManager

        mapView = MapView(this)
        mapView.onCreate(savedInstanceState)

        sender = NavigationBleSender(
            clockMs = { SystemClock.elapsedRealtime() },
            send = { json -> gattClient.sendNavigation(json) },
        )

        val root = FrameLayout(this)
        root.setBackgroundColor(Ui.BG)
        root.addView(mapView, FrameLayout.LayoutParams(-1, -1))
        buildMapOverlay()
        root.addView(mapOverlay, FrameLayout.LayoutParams(-1, -1))

        destinationView = DestinationView(
            this,
            onSearch = { searchPlaces(it) },
            onChoose = { chooseDestination(it) },
            onFixLocation = { openLocationFix() },
        )
        connectView = ConnectView(
            this,
            onScan = { rescan() },
            onSelect = { address, _ -> connectTo(address) },
            onSkip = { goTo(Screen.DESTINATION) },
        )
        root.addView(destinationView, FrameLayout.LayoutParams(-1, -1))
        root.addView(connectView, FrameLayout.LayoutParams(-1, -1))
        setContentView(root)
        applySystemBarInsets(root, listOf(connectView, destinationView, mapOverlay))

        setupBle()

        mapView.getMapAsync { m ->
            map = m
            m.setStyle(Style.Builder().fromUri(STYLE_URL)) {
                styleLoaded = true
                currentLocation?.let { showLocationOnMap(it, moveCamera = true) }
            }
        }

        if (Build.VERSION.SDK_INT >= 33) {
            // targetSdk 36+: onBackPressed() is not called on API 33+, an OnBackInvokedCallback is used instead
            val callback = android.window.OnBackInvokedCallback { if (!handleBack()) finish() }
            onBackInvokedDispatcher.registerOnBackInvokedCallback(
                android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, callback)
        }
        goTo(Screen.CONNECT)      // scanning starts in onResume (one place only: avoids duplicate permission prompts)
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        mapView.onSaveInstanceState(outState)
    }

    override fun onStart() { super.onStart(); mapView.onStart() }

    override fun onResume() {
        super.onResume()
        mapView.onResume()
        rotationSensor?.let { sensorManager.registerListener(compassListener, it, SensorManager.SENSOR_DELAY_GAME) }
        if (screen != Screen.CONNECT) startLocationUpdates()
        handler.removeCallbacks(ticker)
        handler.post(ticker)
        if (screen == Screen.CONNECT && (linkState == GattClient.State.IDLE || linkState == GattClient.State.FAILED)) startScan()
        updateDestinationStatus()
    }

    override fun onPause() {
        handler.removeCallbacks(ticker)
        locationManager.removeUpdates(locationListener)
        sensorManager.unregisterListener(compassListener)
        stopScanTimers()
        bleManager.stopScan()          // the GATT link is deliberately kept so it is still up when the app returns
        mapView.onPause()
        super.onPause()
    }

    override fun onStop() { mapView.onStop(); super.onStop() }
    override fun onLowMemory() { super.onLowMemory(); mapView.onLowMemory() }

    override fun onDestroy() {
        handler.removeCallbacksAndMessages(null)
        if (::gattClient.isInitialized) gattClient.close()
        executor.shutdownNow()
        mapView.onDestroy()
        super.onDestroy()
    }

    // =================================================================================== screens

    private fun buildMapOverlay() {
        mapOverlay = FrameLayout(this)
        bottomBar = BottomInfoBar(this)
        val m = Ui.dp(this, 12)
        mapOverlay.addView(bottomBar, FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM).apply {
            setMargins(m, 0, m, m * 2)
        })
        val endButton = Ui.button(this, "End", false) { endNavigation() }
        overviewButton = Ui.button(this, "Overview", false) { toggleOverview() }
        val topRight = android.widget.LinearLayout(this).apply { orientation = android.widget.LinearLayout.VERTICAL }
        topRight.addView(overviewButton, Ui.lp(-2, -2))
        topRight.addView(endButton, Ui.lp(-2, -2, 8, this))
        mapOverlay.addView(topRight, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.END).apply {
            setMargins(0, Ui.dp(this@MainActivity, 40), m, 0)
        })
        mapOverlay.visibility = View.GONE
    }

    /** targetSdk 35+ draws edge-to-edge: keep our controls clear of the status and gesture/navigation bars. */
    @Suppress("DEPRECATION")
    private fun applySystemBarInsets(root: View, targets: List<View>) {
        root.setOnApplyWindowInsetsListener { _, insets ->
            val top: Int
            val bottom: Int
            if (Build.VERSION.SDK_INT >= 30) {
                val bars = insets.getInsets(android.view.WindowInsets.Type.systemBars())
                top = bars.top; bottom = bars.bottom
            } else {
                top = insets.systemWindowInsetTop; bottom = insets.systemWindowInsetBottom
            }
            targets.forEach { it.setPadding(0, top, 0, bottom) }
            insets
        }
        root.requestApplyInsets()
    }

    private fun goTo(s: Screen) {
        screen = s
        connectView.visibility = if (s == Screen.CONNECT) View.VISIBLE else View.GONE
        destinationView.visibility = if (s == Screen.DESTINATION) View.VISIBLE else View.GONE
        mapOverlay.visibility = if (s == Screen.MAP) View.VISIBLE else View.GONE
        if (s != Screen.CONNECT) {
            stopScanTimers()
            bleManager.stopScan()
            startLocationUpdates()
        }
        if (s == Screen.DESTINATION) updateDestinationStatus()
        refreshBar()
    }

    /** @return true when Back was consumed; false = let the system leave the app. */
    private fun handleBack(): Boolean = when (screen) {
        Screen.MAP -> { endNavigation(); true }
        Screen.DESTINATION -> true            // nothing behind it: stay
        Screen.CONNECT -> false
    }

    @Suppress("DEPRECATION")
    override fun onBackPressed() {            // API 26..32
        if (!handleBack()) super.onBackPressed()
    }

    // =================================================================================== BLE

    private fun setupBle() {
        bleManager = BleManager(
            this,
            onDeviceFound = { name, address, rssi ->
                scanFoundAny = true
                connectView.showDevice(name, address, rssi)
            },
            onScanError = { message ->
                stopScanTimers()
                connectView.showError(message)
            },
        )
        gattClient = GattClient(this, object : GattClient.Listener {
            override fun onStateChanged(state: GattClient.State, detail: String) = onLinkState(state, detail)
            override fun onVehicleData(data: VehicleData) {
                tracker.onData(data, SystemClock.elapsedRealtime())
                refreshBar()
            }
            override fun onNavigationDelivery(json: String, delivered: Boolean) = sender.onDelivery(json, delivered)
        })
    }

    private fun onLinkState(state: GattClient.State, detail: String) {
        val wasReady = linkState == GattClient.State.READY
        linkState = state
        linkDetail = detail
        val ready = state == GattClient.State.READY
        tracker.onLinkReady(ready)
        if (ready && !wasReady) sender.onLinkReady()
        if (!ready && wasReady) sender.onLinkLost()

        if (screen == Screen.CONNECT) {
            connectView.showLinkState(state, detail)
            if (ready) goTo(Screen.DESTINATION)      // only after the subscription was acknowledged by the Pi
        }
        updateDestinationStatus()
        refreshBar()
    }

    private fun requestBlePermissions(): Boolean {
        val needed = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
        else arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
        val missing = needed.filter { ActivityCompat.checkSelfPermission(this, it) != PackageManager.PERMISSION_GRANTED }
        if (missing.isEmpty()) return true
        ActivityCompat.requestPermissions(this, missing.toTypedArray(), REQ_BLE)
        return false
    }

    @Suppress("DEPRECATION")
    private fun startScan() {
        if (screen != Screen.CONNECT) return
        if (!requestBlePermissions()) return
        if (!bleManager.isBluetoothEnabled()) {
            connectView.showError("Bluetooth is turned off.")
            try {
                startActivityForResult(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE), REQ_ENABLE_BT)
            } catch (e: Exception) {
                Log.w(TAG, "cannot ask to enable Bluetooth: $e")
            }
            return
        }
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S && !LocationManagerCompat.isLocationEnabled(locationManager)) {
            connectView.showError("Android needs Location switched on to scan for Bluetooth devices. Turn it on and scan again.")
            return
        }
        stopScanTimers()
        scanFoundAny = false
        connectView.showScanning()
        bleManager.startScan(filtered = true)
        handler.postDelayed(scanFallback, SCAN_FILTERED_MS)
        handler.postDelayed(scanEnd, SCAN_TOTAL_MS)
    }

    /** Nothing found with the service-UUID filter: some phones mishandle 128-bit filters, so look at all adverts. */
    private fun onScanFilteredTimeout() {
        if (scanFoundAny) return
        Log.i(TAG, "no device with the filtered scan, retrying with a software filter")
        bleManager.startScan(filtered = false)
    }

    private fun onScanEnd() {
        bleManager.stopScan()
        connectView.showScanStopped(scanFoundAny)
    }

    private fun stopScanTimers() {
        handler.removeCallbacks(scanFallback)
        handler.removeCallbacks(scanEnd)
    }

    private fun rescan() {
        gattClient.disconnect()
        startScan()
    }

    private fun connectTo(address: String) {
        stopScanTimers()
        bleManager.stopScan()
        connectView.showLinkState(GattClient.State.CONNECTING, "Connecting…")
        gattClient.connect(address)
    }

    // =================================================================================== destination / routing

    private fun chooseDestination(place: Place) {
        pendingPlace = place
        destinationView.clearResults()
        if (currentLocation == null) {
            destinationView.setStatus("Waiting for a GPS position… the route to ${place.shortName} starts automatically.", Ui.TEXT, true)
            handler.removeCallbacks(noFixNotice)
            handler.postDelayed(noFixNotice, NO_FIX_NOTICE_MS)
            startLocationUpdates()
        } else {
            computeRoute(place)
        }
    }

    private fun onNoFixNotice() {
        if (pendingPlace == null || currentLocation != null) return
        val why = when (locationProblem) {
            LocationProblem.SERVICES_OFF -> "Location services are off - switch them on."
            LocationProblem.NO_PERMISSION -> "Location permission is missing."
            LocationProblem.NONE -> "Still no GPS fix - move to open sky."
        }
        destinationView.setStatus("$why Your destination is kept and the route starts as soon as a position arrives.", Ui.WARN, false)
    }

    private fun searchPlaces(query: String) {
        destinationView.clearResults()
        destinationView.setStatus("Searching…", Ui.TEXT, true)
        executor.execute {
            val outcome = try {
                Result.success(RoutePlanner.parsePlaces(httpGet(RoutePlanner.searchUrl(query))))
            } catch (e: Exception) {
                Result.failure(e)
            }
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                outcome.onSuccess { places ->
                    if (places.isEmpty()) destinationView.setStatus("Nothing found for \"$query\". Try a fuller address.", Ui.WARN, false)
                    else {
                        destinationView.setStatus("Choose your destination", Ui.TEXT, false)
                        destinationView.showResults(places)
                    }
                }.onFailure { destinationView.setStatus(describeNetworkError(it), Ui.ERR, false) }
            }
        }
    }

    private fun computeRoute(place: Place) {
        val from = currentLocation ?: return
        if (routing) return
        routing = true
        val id = ++requestId
        destinationView.setStatus("Planning route to ${place.shortName}…", Ui.TEXT, true)
        executor.execute {
            val outcome = try {
                Result.success(RoutePlanner.parseRoute(httpGet(
                    RoutePlanner.routeUrl(from.latitude, from.longitude, place.lat, place.lon))))
            } catch (e: Exception) {
                Result.failure(e)
            }
            runOnUiThread {
                if (isDestroyed || id != requestId) return@runOnUiThread
                routing = false
                pendingPlace = null
                outcome.onSuccess { startNavigation(place, it) }
                    .onFailure { destinationView.setStatus(describeNetworkError(it), Ui.ERR, false) }
            }
        }
    }

    private fun startNavigation(place: Place, r: Route) {
        route = r
        val ctl = NavigationController(r, place.shortName)
        controller = ctl
        arrivalScheduled = false
        followUser = true
        overviewButton.text = "Overview"
        drawRoute(r, place)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        goTo(Screen.MAP)
        // initial update straight after the route is calculated, based on where the rider is right now
        val loc = currentLocation
        applyNavigation(if (loc != null) ctl.update(loc.latitude, loc.longitude) else ctl.initial())
        loc?.let { followCamera(it) }
    }

    private fun applyNavigation(u: NavigationUpdate) {
        lastNav = u
        bottomBar.showTurn(u)
        sender.submit(u)
        if (u.status == NavStatus.ARRIVED && !arrivalScheduled) {
            arrivalScheduled = true
            handler.postDelayed(endAfterArrival, ARRIVAL_IDLE_DELAY_MS)
        }
    }

    private fun endNavigation() {
        handler.removeCallbacks(endAfterArrival)
        sender.stop()                       // tells the dashboard once (status "idle") -> it returns to standby
        controller = null
        route = null
        lastNav = null
        pendingPlace = null
        routing = false
        requestId++
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        map?.let { m ->
            routeLine?.let { m.removePolyline(it) }
            destinationMarker?.let { m.removeMarker(it) }
        }
        routeLine = null
        destinationMarker = null
        bottomBar.showTurn(null)
        destinationView.setStatus("", Ui.MUTED, false)
        goTo(Screen.DESTINATION)
    }

    // =================================================================================== location

    private val locationListener = object : LocationListener {
        override fun onLocationChanged(location: Location) = onFix(location)
        override fun onProviderEnabled(provider: String) { startLocationUpdates() }
        override fun onProviderDisabled(provider: String) { checkLocationServices() }
        @Deprecated("Deprecated in Java")
        override fun onStatusChanged(provider: String?, status: Int, extras: Bundle?) {}
    }

    private fun hasFine() = ActivityCompat.checkSelfPermission(this, Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED
    private fun hasCoarse() = ActivityCompat.checkSelfPermission(this, Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED

    private fun checkLocationServices(): Boolean {
        val on = LocationManagerCompat.isLocationEnabled(locationManager)
        locationProblem = if (on) locationProblem.takeIf { it != LocationProblem.SERVICES_OFF } ?: LocationProblem.NONE
        else LocationProblem.SERVICES_OFF
        updateDestinationStatus()
        return on
    }

    private fun startLocationUpdates() {
        if (!hasFine() && !hasCoarse()) {
            locationProblem = LocationProblem.NO_PERMISSION
            updateDestinationStatus()
            ActivityCompat.requestPermissions(
                this,
                arrayOf(Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION),
                REQ_LOCATION,
            )
            return
        }
        approximateOnly = !hasFine()
        locationProblem = LocationProblem.NONE
        if (!checkLocationServices()) return
        try {
            locationManager.removeUpdates(locationListener)
            val all = locationManager.allProviders
            val providers = listOf(LocationManager.GPS_PROVIDER, LocationManager.NETWORK_PROVIDER)
                .filter { it in all }
                .filter { it != LocationManager.GPS_PROVIDER || hasFine() }      // GPS needs the precise permission
            for (p in providers) {
                locationManager.requestLocationUpdates(p, 1000L, 0f, locationListener)
                locationManager.getLastKnownLocation(p)?.let { onFix(it) }       // cached fix gets us going immediately
            }
            Log.d(TAG, "location providers: $providers")
        } catch (e: SecurityException) {
            locationProblem = LocationProblem.NO_PERMISSION
        } catch (e: Exception) {
            Log.e(TAG, "location init failed", e)
        }
        updateDestinationStatus()
    }

    private fun onFix(loc: Location) {
        // getLastKnownLocation() can hand back a fix that is hours old: never route or guide from it.
        val ageMs = (SystemClock.elapsedRealtimeNanos() - loc.elapsedRealtimeNanos) / 1_000_000L
        if (ageMs > MAX_FIX_AGE_MS) return
        val cur = currentLocation
        val accepted = LocationSelector.isBetter(
            loc.time, if (loc.hasAccuracy()) loc.accuracy else 100f,
            cur?.time, cur?.let { if (it.hasAccuracy()) it.accuracy else 100f },
        )
        if (!accepted) return
        currentLocation = loc
        locationProblem = LocationProblem.NONE
        updateDestinationStatus()
        showLocationOnMap(loc, moveCamera = controller == null)

        controller?.let { ctl ->
            applyNavigation(ctl.update(loc.latitude, loc.longitude))
            if (followUser) followCamera(loc)
        }
        val p = pendingPlace
        if (p != null && !routing) {
            handler.removeCallbacks(noFixNotice)
            Log.d(TAG, "GPS acquired, starting pending destination ${p.shortName}")
            computeRoute(p)
        }
    }

    private fun updateDestinationStatus() {
        if (!::destinationView.isInitialized) return
        val loc = currentLocation
        when {
            locationProblem == LocationProblem.NO_PERMISSION ->
                destinationView.setGpsStatus("Location permission is needed to find your position.", Ui.ERR, true)
            locationProblem == LocationProblem.SERVICES_OFF ->
                destinationView.setGpsStatus("Location services are off.", Ui.ERR, true)
            loc == null ->
                destinationView.setGpsStatus("GPS: waiting for a fix…", Ui.WARN, false)
            else -> {
                val acc = if (loc.hasAccuracy()) " (±${loc.accuracy.toInt()} m)" else ""
                destinationView.setGpsStatus(
                    if (approximateOnly) "GPS: approximate only$acc - allow precise location for navigation" else "GPS: fix OK$acc",
                    if (approximateOnly) Ui.WARN else Ui.OK, approximateOnly)
            }
        }
        val ready = linkState == GattClient.State.READY
        destinationView.setDashboardStatus(
            if (ready) "Dashboard: connected" else "Dashboard: ${dashboardProblem()}",
            if (ready) Ui.OK else Ui.WARN)
    }

    private fun dashboardProblem(): String = when (linkState) {
        GattClient.State.RECONNECTING -> "reconnecting…"
        GattClient.State.IDLE -> "not connected"
        GattClient.State.FAILED -> linkDetail
        else -> "connecting…"
    }

    private fun openLocationFix() {
        try {
            if (locationProblem == LocationProblem.SERVICES_OFF) {
                startActivity(Intent(Settings.ACTION_LOCATION_SOURCE_SETTINGS))
            } else if (!hasFine() && Build.VERSION.SDK_INT >= 23 && shouldShowRequestPermissionRationale(Manifest.permission.ACCESS_FINE_LOCATION)) {
                startLocationUpdates()
            } else {
                startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", packageName, null)))
            }
        } catch (e: Exception) {
            Log.w(TAG, "cannot open settings: $e")
        }
    }

    // =================================================================================== map

    private fun showLocationOnMap(loc: Location, moveCamera: Boolean) {
        val m = map ?: return
        if (!styleLoaded) return
        val pos = LatLng(loc.latitude, loc.longitude)
        updateDirectionCone(m, loc)
        if (locationMarker == null) {
            locationMarker = m.addMarker(MarkerOptions().position(pos).title("Your Location"))
            m.animateCamera(CameraUpdateFactory.newLatLngZoom(pos, 16.0))
        } else {
            locationMarker?.position = pos
            if (moveCamera && screen == Screen.MAP) m.animateCamera(CameraUpdateFactory.newLatLngZoom(pos, 16.0))
        }
    }

    private fun followCamera(loc: Location) {
        map?.animateCamera(CameraUpdateFactory.newLatLngZoom(LatLng(loc.latitude, loc.longitude), 17.0))
    }

    private fun drawRoute(r: Route, place: Place) {
        val m = map ?: return
        routeLine?.let { m.removePolyline(it) }
        destinationMarker?.let { m.removeMarker(it) }
        routeLine = m.addPolyline(
            PolylineOptions().addAll(r.points.map { LatLng(it.lat, it.lon) }).color(Color.BLUE).width(6f))
        destinationMarker = m.addMarker(
            MarkerOptions().position(LatLng(place.lat, place.lon)).title(place.shortName))
    }

    private fun toggleOverview() {
        val m = map ?: return
        val r = route ?: return
        followUser = !followUser
        overviewButton.text = if (followUser) "Overview" else "Follow"
        if (followUser) {
            currentLocation?.let { followCamera(it) }
        } else {
            m.animateCamera(CameraUpdateFactory.newLatLngZoom(centerOf(r.points), zoomToFit(r.points)))
        }
    }

    private fun centerOf(points: List<GeoPoint>): LatLng {
        val minLat = points.minOf { it.lat }; val maxLat = points.maxOf { it.lat }
        val minLon = points.minOf { it.lon }; val maxLon = points.maxOf { it.lon }
        return LatLng((minLat + maxLat) / 2, (minLon + maxLon) / 2)
    }

    /** Zoom at which the route's bounding box roughly fills the screen (256-px-tile web-mercator rule of thumb). */
    private fun zoomToFit(points: List<GeoPoint>): Double {
        val lat = points.maxOf { it.lat } - points.minOf { it.lat }
        val lon = points.maxOf { it.lon } - points.minOf { it.lon }
        val span = max(max(lon, lat * 1.6), 0.0005) * 1.4
        val widthDp = resources.displayMetrics.widthPixels / resources.displayMetrics.density
        return (ln(360.0 * widthDp / 512.0 / span) / ln(2.0)).coerceIn(3.0, 17.0)
    }

    private val compassListener = object : SensorEventListener {
        override fun onSensorChanged(event: SensorEvent) {
            if (event.sensor.type != Sensor.TYPE_ROTATION_VECTOR) return
            val matrix = FloatArray(9)
            val orientation = FloatArray(3)
            SensorManager.getRotationMatrixFromVector(matrix, event.values)
            SensorManager.getOrientation(matrix, orientation)
            val bearing = (Math.toDegrees(orientation[0].toDouble()).toFloat() + 360f) % 360f
            val now = SystemClock.elapsedRealtime()
            if (now - lastConeMs < CONE_MIN_INTERVAL_MS) return      // the sensor fires ~50x/s; the map needs ~10x/s
            lastConeMs = now
            lastBearing = bearing
            val loc = currentLocation
            val m = map
            if (loc != null && m != null && styleLoaded) updateDirectionCone(m, loc)
        }
        override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) {}
    }

    private fun updateDirectionCone(m: MapLibreMap, loc: Location) {
        val points = mutableListOf(LatLng(loc.latitude, loc.longitude))
        val radius = 35.0
        val earth = 6371000.0
        for (angle in -25..25 step 5) {
            val bearing = Math.toRadians((lastBearing + angle).toDouble())
            val lat1 = Math.toRadians(loc.latitude)
            val lon1 = Math.toRadians(loc.longitude)
            val d = radius / earth
            val lat2 = Math.asin(Math.sin(lat1) * Math.cos(d) + Math.cos(lat1) * Math.sin(d) * Math.cos(bearing))
            val lon2 = lon1 + Math.atan2(
                Math.sin(bearing) * Math.sin(d) * Math.cos(lat1),
                Math.cos(d) - Math.sin(lat1) * Math.sin(lat2))
            points.add(LatLng(Math.toDegrees(lat2), Math.toDegrees(lon2)))
        }
        points.add(points.first())
        val cone = directionCone
        if (cone == null) {
            directionCone = m.addPolygon(
                PolygonOptions().addAll(points)
                    .fillColor(Color.argb(65, 33, 150, 243))
                    .strokeColor(Color.argb(110, 33, 150, 243)))
        } else {
            cone.points = points
        }
    }

    // =================================================================================== bottom bar / helpers

    private fun refreshBar() {
        if (!::bottomBar.isInitialized) return
        val snap = tracker.snapshot(SystemClock.elapsedRealtime())
        val linkText = when {
            linkState == GattClient.State.READY && snap.link == VehicleLink.STALE ->
                "Dashboard connected - vehicle data not live"
            linkState == GattClient.State.READY -> null
            linkState == GattClient.State.RECONNECTING -> "Dashboard disconnected - reconnecting…"
            linkState == GattClient.State.FAILED -> "Dashboard link failed: $linkDetail"
            else -> "Dashboard not connected"
        }
        bottomBar.showVehicle(snap, linkText)
    }

    private fun httpGet(address: String): String {
        val c = URL(address).openConnection() as HttpURLConnection
        try {
            c.connectTimeout = 15000
            c.readTimeout = 15000
            c.setRequestProperty("User-Agent", "MVista-Android/1.0")
            val code = c.responseCode
            if (code != 200) throw java.io.IOException("Server error $code")
            return c.inputStream.bufferedReader().use { it.readText() }
        } finally {
            c.disconnect()
        }
    }

    private fun describeNetworkError(e: Throwable): String = when (e) {
        is UnknownHostException -> "No internet connection. Check mobile data or Wi-Fi and try again."
        is SocketTimeoutException -> "The map service did not answer in time. Try again."
        is IllegalArgumentException -> e.message ?: "No route found"
        else -> "Could not complete the request: ${e.message ?: e.javaClass.simpleName}"
    }

    // =================================================================================== permissions / results

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        when (requestCode) {
            REQ_BLE -> {
                if (grantResults.isNotEmpty() && grantResults.all { it == PackageManager.PERMISSION_GRANTED }) startScan()
                else connectView.showError("Bluetooth permission is required to find the dashboard. Allow it and scan again.")
            }
            REQ_LOCATION -> {
                if (grantResults.any { it == PackageManager.PERMISSION_GRANTED }) startLocationUpdates()
                else {
                    locationProblem = LocationProblem.NO_PERMISSION
                    updateDestinationStatus()
                }
            }
        }
    }

    @Suppress("DEPRECATION")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQ_ENABLE_BT) {
            if (resultCode == RESULT_OK) startScan()
            else connectView.showError("Bluetooth stays off - turn it on to find the dashboard.")
        }
    }
}
