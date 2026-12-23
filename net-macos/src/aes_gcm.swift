// SPDX-License-Identifier: GPL-3.0-only
// CryptoKit AES-GCM behind a C interface (aes_gcm_mac.cpp). CommonCrypto has no public GCM.

import CryptoKit
import Foundation

private final class Key {
    let key: SymmetricKey
    init(_ key: SymmetricKey) { self.key = key }
}

// Wraps the caller's bytes without copying them; valid for the duration of the call only.
private func borrow(_ bytes: UnsafePointer<UInt8>?, _ count: Int) -> Data {
    guard let bytes, count > 0 else { return Data() }
    return Data(bytesNoCopy: UnsafeMutableRawPointer(mutating: bytes), count: count, deallocator: .none)
}

@_cdecl("ed_aesgcm_create")
public func edAesGcmCreate(_ key: UnsafePointer<UInt8>, _ keyBytes: Int) -> UnsafeMutableRawPointer {
    let context = Key(SymmetricKey(data: UnsafeBufferPointer(start: key, count: keyBytes)))
    return Unmanaged.passRetained(context).toOpaque()
}

@_cdecl("ed_aesgcm_destroy")
public func edAesGcmDestroy(_ context: UnsafeMutableRawPointer) {
    Unmanaged<Key>.fromOpaque(context).release()
}

// `out` holds size bytes, `tag` 16.
@_cdecl("ed_aesgcm_seal")
public func edAesGcmSeal(
    _ context: UnsafeMutableRawPointer, _ iv: UnsafePointer<UInt8>,
    _ aad: UnsafePointer<UInt8>?, _ aadSize: Int,
    _ plain: UnsafePointer<UInt8>?, _ size: Int,
    _ out: UnsafeMutablePointer<UInt8>?, _ tag: UnsafeMutablePointer<UInt8>
) -> Bool {
    let key = Unmanaged<Key>.fromOpaque(context).takeUnretainedValue().key
    do {
        let nonce = try AES.GCM.Nonce(data: borrow(iv, 12))
        let box = try AES.GCM.seal(borrow(plain, size), using: key, nonce: nonce,
                                   authenticating: borrow(aad, aadSize))
        if let out, size > 0 { box.ciphertext.copyBytes(to: out, count: size) }
        box.tag.copyBytes(to: tag, count: 16)
        return true
    } catch {
        return false
    }
}

@_cdecl("ed_aesgcm_open")
public func edAesGcmOpen(
    _ context: UnsafeMutableRawPointer, _ iv: UnsafePointer<UInt8>,
    _ aad: UnsafePointer<UInt8>?, _ aadSize: Int,
    _ sealed: UnsafePointer<UInt8>?, _ size: Int,
    _ tag: UnsafePointer<UInt8>, _ out: UnsafeMutablePointer<UInt8>?
) -> Bool {
    let key = Unmanaged<Key>.fromOpaque(context).takeUnretainedValue().key
    do {
        let nonce = try AES.GCM.Nonce(data: borrow(iv, 12))
        let box = try AES.GCM.SealedBox(nonce: nonce, ciphertext: borrow(sealed, size), tag: borrow(tag, 16))
        let plain = try AES.GCM.open(box, using: key, authenticating: borrow(aad, aadSize))
        if let out, size > 0 { plain.copyBytes(to: out, count: size) }
        return true
    } catch {
        return false
    }
}
