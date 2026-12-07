/*
 * MoonlightWeb — frontend TNR. Copyright (C) 2026 Bruno Martin. GPLv3.
 *
 * An IndexedDB in memory, as much of it as pairingCrypto.js uses: open() with
 * its upgrade, one object store, get() and put() in a transaction. Values are
 * kept as given (no structured clone), so a CryptoKey stays a CryptoKey.
 */

export function fakeIndexedDb() {
    const stores = new Map();
    const db = {
        objectStoreNames: { contains: (name) => stores.has(name) },
        createObjectStore: (name) => {
            stores.set(name, new Map());
        },
        transaction: (name) => {
            const store = stores.get(name);
            const tx = { oncomplete: null, onerror: null };
            tx.objectStore = () => ({
                get: (key) => {
                    const req = { onsuccess: null, onerror: null };
                    queueMicrotask(() => {
                        req.result = store.get(key);
                        req.onsuccess?.();
                    });
                    return req;
                },
                put: (value, key) => {
                    store.set(key, value);
                    queueMicrotask(() => tx.oncomplete?.());
                },
            });
            return tx;
        },
    };
    return {
        open: () => {
            const req = { onsuccess: null, onerror: null, onupgradeneeded: null };
            queueMicrotask(() => {
                req.result = db;
                req.onupgradeneeded?.();
                req.onsuccess?.();
            });
            return req;
        },
        /** The record kept under @p key in the store named @p store, as stored. */
        record: (key, store = 'keys') => stores.get(store)?.get(key),
    };
}
