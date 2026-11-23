# R8/ProGuard. Сейчас minify выключен; правила заготовлены для будущего release.
# Не логировать токены/пароли даже в debug.
-keepattributes SourceFile,LineNumberTable

# OkHttp/Okio
-dontwarn okhttp3.**
-dontwarn okio.**
-dontwarn org.conscrypt.**
-dontwarn org.bouncycastle.**
-dontwarn org.openjsse.**
