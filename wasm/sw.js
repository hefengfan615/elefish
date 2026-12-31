"use strict";

// Service worker for Elefish:
// - pikafish.nnue is immutable and cached forever (cache-first).
// - wasm/js/frontend use network-first so online users get the latest engine
//   without re-downloading NNUE; cached copies keep offline use working.

var CACHE_NAME = "elefish-v1";
var CORE_ASSETS = [
  "./",
  "./index.html",
  "./elefish.js",
  "./elefish.wasm",
  "./engine.js",
  "./engine-worker.js",
  "./board.js",
  "./position.js",
  "./cchess.js"
];

self.addEventListener("install", function(event) {
  event.waitUntil(
    caches.open(CACHE_NAME).then(function(cache) {
      return cache.addAll(CORE_ASSETS).catch(function(err) {
        console.warn("precache failed", err);
      });
    }).then(function() {
      return self.skipWaiting();
    })
  );
});

self.addEventListener("activate", function(event) {
  event.waitUntil(self.clients.claim());
});

function cacheFirstPermanent(request) {
  return caches.open(CACHE_NAME).then(function(cache) {
    return cache.match(request).then(function(hit) {
      if (hit) {
        return hit;
      }
      return fetch(request).then(function(resp) {
        if (resp && resp.ok) {
          cache.put(request, resp.clone());
        }
        return resp;
      });
    });
  });
}

function networkFirst(request) {
  return caches.open(CACHE_NAME).then(function(cache) {
    var fresh = new Request(request.url, {
      cache: "no-cache",
      credentials: "same-origin"
    });
    return fetch(fresh).then(function(resp) {
      if (resp && resp.ok) {
        cache.put(request, resp.clone());
      }
      return resp;
    }).catch(function() {
      return cache.match(request).then(function(hit) {
        return hit || Response.error();
      });
    });
  });
}

self.addEventListener("fetch", function(event) {
  if (event.request.method !== "GET") {
    return;
  }
  var url = new URL(event.request.url);
  if (url.origin !== self.location.origin) {
    return;
  }
  if (/\/pikafish\.nnue$/.test(url.pathname)) {
    event.respondWith(cacheFirstPermanent(event.request));
  } else {
    event.respondWith(networkFirst(event.request));
  }
});
