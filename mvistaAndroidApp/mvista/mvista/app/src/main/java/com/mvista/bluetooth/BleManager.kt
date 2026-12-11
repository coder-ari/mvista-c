package com.mvista.bluetooth

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothManager
import android.bluetooth.le.BluetoothLeScanner
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.ParcelUuid
import androidx.core.content.ContextCompat

/**
 * BLE scanner for the MVista dashboard.
 *
 * Normal mode: hardware-filtered scan for the MVista service UUID, so only the dashboard is reported.
 * Fallback mode ([filtered] = false): unfiltered scan (some phones mishandle 128-bit service filters) where results
 * are filtered in software - only devices advertising the service UUID or named "MVistaPi" are reported.
 * Results are delivered on the main thread.
 */
class BleManager(
    private val context: Context,
    private val onDeviceFound: (name: String, address: String, rssi: Int) -> Unit,
    private val onScanError: (String) -> Unit,
) {
    private val bluetoothManager =
        context.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager

    private val bluetoothAdapter: BluetoothAdapter?
        get() = bluetoothManager.adapter

    private var bleScanner: BluetoothLeScanner? = null
    private var isScanning = false
    private var softwareFilter = false

    private val scanCallback = object : ScanCallback() {

        override fun onScanResult(callbackType: Int, result: ScanResult) {
            val device = result.device
            val record = result.scanRecord
            val advertisedName = record?.deviceName
            val hasService = record?.serviceUuids?.any { it.uuid == MvistaProtocol.SERVICE_UUID } == true
            if (softwareFilter && !hasService && advertisedName != MvistaProtocol.DEVICE_NAME) return
            val name = advertisedName
                ?: try { device.name } catch (e: SecurityException) { null }
                ?: MvistaProtocol.DEVICE_NAME
            onDeviceFound(name, device.address, result.rssi)
        }

        override fun onScanFailed(errorCode: Int) {
            isScanning = false
            onScanError("Bluetooth scan failed (error $errorCode)")
        }
    }

    fun hasRequiredPermissions(): Boolean =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            granted(Manifest.permission.BLUETOOTH_SCAN) && granted(Manifest.permission.BLUETOOTH_CONNECT)
        } else {
            granted(Manifest.permission.ACCESS_FINE_LOCATION)
        }

    private fun granted(p: String) =
        ContextCompat.checkSelfPermission(context, p) == PackageManager.PERMISSION_GRANTED

    fun isBluetoothEnabled(): Boolean =
        try { bluetoothAdapter?.isEnabled == true } catch (e: SecurityException) { false }

    @SuppressLint("MissingPermission")
    fun startScan(filtered: Boolean = true) {
        if (!hasRequiredPermissions()) { onScanError("Bluetooth permission not granted"); return }
        val adapter = bluetoothAdapter
        if (adapter == null) { onScanError("This phone has no Bluetooth"); return }
        if (!isBluetoothEnabled()) { onScanError("Bluetooth is turned off"); return }
        if (isScanning) stopScan()
        try {
            val scanner = adapter.bluetoothLeScanner
            if (scanner == null) { onScanError("Bluetooth scanner unavailable"); return }
            bleScanner = scanner
            softwareFilter = !filtered
            val filters = if (filtered) {
                listOf(ScanFilter.Builder().setServiceUuid(ParcelUuid(MvistaProtocol.SERVICE_UUID)).build())
            } else {
                emptyList()
            }
            val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
            scanner.startScan(filters, settings, scanCallback)
            isScanning = true
        } catch (e: SecurityException) {
            onScanError("Bluetooth permission error")
        } catch (e: Exception) {
            onScanError("Unable to start the scan: ${e.message}")
        }
    }

    @SuppressLint("MissingPermission")
    fun stopScan() {
        if (!isScanning) return
        try {
            bleScanner?.stopScan(scanCallback)
        } catch (e: Exception) {
            // permission revoked / adapter turned off while scanning: nothing left to stop
        } finally {
            isScanning = false
        }
    }

    fun isScanning(): Boolean = isScanning
}
