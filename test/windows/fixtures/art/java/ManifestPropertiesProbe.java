package com.trebledot.stone.runtime;

import android.content.ComponentName;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import java.util.List;

/** Exercises manifest properties through the real image PackageManager proxy. */
public final class ManifestPropertiesProbe {
    private static void check(boolean value,String message) { if(!value) throw new AssertionError(message); }
    public static int run(AssetManager assets,String unused) throws Exception {
        ArtPackage apk=ArtPackage.openApplication(assets,"/data/application.apk");
        ArtApplication app=ArtApplication.start(apk);
        PackageManager manager=app.context.getPackageManager();
        String name=apk.applicationInfo.packageName;
        check(manager.getProperty("stone.property.boolean",name).getBoolean(),"application boolean property");
        check(manager.getProperty("stone.property.integer",name).getInteger()==42,"integer property");
        check(manager.getProperty("stone.property.float",name).getFloat()==1.5f,"float property");
        check(manager.getProperty("stone.property.string",name).getString().equals("image property"),"string property");
        check(manager.getProperty("stone.property.resource",name).getResourceId()==apk.resources.getIdentifier("app_name","string",name),"resource property identity");
        ComponentName activity=new ComponentName(name,name+".CitActivity");
        PackageManager.Property component=manager.getProperty("stone.property.boolean",activity);
        check(component.isBoolean() && !component.getBoolean() && activity.getClassName().equals(component.getClassName()),"component property scope");
        List<PackageManager.Property> applications=manager.queryApplicationProperty("stone.property.boolean");
        check(applications.size()==1 && applications.get(0).getBoolean() && applications.get(0).getClassName()==null
            && name.equals(applications.get(0).getPackageName()),"query application property");
        check(manager.queryActivityProperty("stone.property.boolean").size()==1,"query Activity property");
        check(manager.queryServiceProperty("stone.property.boolean").isEmpty(),"component kind isolation");
        check(manager.queryApplicationProperty("stone.property.absent").isEmpty(),"absent query is empty");
        try { manager.getProperty("stone.property.absent",name);throw new AssertionError("missing property accepted"); }
        catch(PackageManager.NameNotFoundException expected) {}
        try { manager.getProperty("stone.property.boolean","com.stone.absent");throw new AssertionError("missing package accepted"); }
        catch(PackageManager.NameNotFoundException expected) {}
        System.out.println("PASS image manifest property types, package/component queries and missing entries");
        return 42;
    }
}
