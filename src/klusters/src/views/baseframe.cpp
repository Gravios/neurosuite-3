/***************************************************************************
                          baseframe.cpp  -  description
                             -------------------
    begin                : Wed Feb 18 2004
    copyright            : (C) 2004 by Lynn Hazan
    email                : lynn.hazan@myrealbox.com
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/
//include files for the application
#include "baseframe.h"
#include "input/inputdispatcher.h"
#include "input/bindingregistry.h"

// include files for Qt
#include <QPaintDevice>
#include <QPainter>
#include <QStyle>

#include <QResizeEvent>
#include <QMouseEvent>
#include <QDebug>
//include files for c/c++ libraries
#include <math.h>

BaseFrame::BaseFrame(int xBorder,int yBorder,QWidget* parent,const QString &name,const QColor& backgroundColor,
                      int minSize,int maxSize ,int windowTopLeft ,int windowBottomRight,int border):
    QFrame(parent),
    MIN_SIZE(minSize),
    MAX_SIZE(maxSize),
    BORDER(border),
    WINDOW_TOP_LEFT(windowTopLeft),
    WINDOW_BOTTOM_RIGHT(windowBottomRight),
    viewport(QRect()),
    window (QRect(QPoint(0,-WINDOW_TOP_LEFT),QPoint(WINDOW_BOTTOM_RIGHT,0))),
    firstClick(0,0),
    isDoubleClick(false),
    drawContentsMode(REDRAW),
    Xborder(xBorder),
    Yborder(yBorder),
    isRubberBandToBeDrawn(false),
    wholeHeightRectangle(false),
    mRubberBand(nullptr)
{
    setObjectName(name);
    setAutoFillBackground(true);
    //Setting of the frame
    setLineWidth (BORDER);
    QPalette palette;
    palette.setColor(backgroundRole(), backgroundColor);
    setPalette(palette);
    setFrameStyle(QFrame::Box|QFrame::Plain);

    int h;
    int s;
    int v;
    backgroundColor.getHsv(&h,&s,&v);
    if((s <= 80 && v >= 240) || (s <= 40 && v >= 220))
        colorLegend = Qt::black;
    else
        colorLegend = Qt::white;


    //Set the minimum size to ensure that the frame rectangle may never be null or invalid.
    setMinimumSize(static_cast<int>(MIN_SIZE*1.05)  + 2 * BORDER,MIN_SIZE  + 2 * BORDER);
    setMaximumSize(MAX_SIZE + 2 * BORDER,MAX_SIZE + 2 * BORDER);

    //Create and set the zoom cursor (a magnifier).

    zoomCursor = QCursor(QPixmap(":/shared-cursors/zoom_cursor"),7,7);
}

BaseFrame::~BaseFrame()
{
}

void BaseFrame::changeBackgroundColor(const QColor& color){
    QPalette palette;
    palette.setColor(backgroundRole(), color);
    setPalette(palette);
    int h;
    int s;
    int v;
    color.getHsv(&h,&s,&v);
    if((s <= 80 && v >= 240) || (s <= 40 && v >= 220))
        colorLegend = Qt::black;
    else
        colorLegend = Qt::white;
    drawContentsMode = REDRAW;
}

bool BaseFrame::dispatchInput(QEvent* e){
    // The one event->command path.  Empty registry (today) -> resolve finds nothing
    // -> returns false -> callers run their existing behavior unchanged.
    return input::dispatch(this, e);
}

void BaseFrame::beginBaseZoom(const QPoint& pos){
    //Assign firstClick
    QRect r(static_cast<QRect>(window));
    firstClick = pos;
    if (!mRubberBand)
        mRubberBand = new KlusterRubberBand(QRubberBand::Rectangle, this);
    //Construct the rubber starting on the selected point (width = 1 and not 0 because bottomRight = left+width-1, same trick for height ;0))
    //or using only the abscissa and the ordinate if the top of the window if the rubber band has to
    //drawn on whole the height of the window.
    if(isRubberBandToBeDrawn && wholeHeightRectangle)
        mRubberBand->setGeometry(QRect(firstClick.x(),r.top(),1,1));
    else
        mRubberBand->setGeometry(QRect(firstClick.x(),firstClick.y(),1,1));
    mRubberBand->show();
}

void BaseFrame::registerInput(input::BindingRegistry& reg){
    // The frame-wide scope: live for any BaseFrame press EXCEPT a view that manages its
    // own primary press (that view keeps the base zoom as an inline fall-through so its
    // Left gestures are tried first — see managesOwnPrimaryPress).  ViewType layer, so a
    // future tool-mode / transient Left gesture (pan, boundary) shadows the zoom.
    reg.addScope({ QStringLiteral("view.frame"), input::Layer::ViewType,
        [](const input::Ctx& c){
            auto* bf = qobject_cast<BaseFrame*>(c.view);
            return bf && !bf->managesOwnPrimaryPress();
        } });

    // The rubber-band ZOOM: a Left press with ANY modifiers begins it.  AtLeast + no
    // required modifier reproduces the old press gate exactly (the inline branch armed on
    // button()==LeftButton and ignored modifiers; Shift only matters at release, where it
    // means shrink).  Gesture kind — invoke() only BEGINS the arm; the drag preview
    // (mouseMoveEvent) and the zoom commit (mouseReleaseEvent) stay in the base handlers.
    input::Command cmd;
    cmd.id       = QStringLiteral("frame.zoomRubberBand");
    cmd.scopeId  = QStringLiteral("view.frame");
    cmd.label    = tr("Rubber-band zoom");
    cmd.category = tr("Zoom");
    cmd.kind     = input::Kind::Gesture;
    cmd.defaultChord = input::Chord::button(Qt::LeftButton, Qt::NoModifier,
                                            input::Phase::Press, input::ModMatch::AtLeast);
    cmd.enabled  = [](const input::Ctx& c){
        auto* bf = qobject_cast<BaseFrame*>(c.view);
        return bf && (bf->mode == ZOOM || bf->isRubberBandToBeDrawn);   // the old inline gate
    };
    cmd.invoke   = [](const input::Ctx& c){
        auto* bf = qobject_cast<BaseFrame*>(c.view);
        if (bf && c.event)
            bf->beginBaseZoom(static_cast<QMouseEvent*>(c.event)->position().toPoint());
    };
    reg.addCommand(cmd);
}

void BaseFrame::mousePressEvent(QMouseEvent* e){
    // Funnel the press through the resolver first; if a command claims it, stop.  The
    // rubber-band ZOOM is now a registered Gesture command (registerInput, plan P0d-z),
    // so for a view that routes its zoom through the registry the dispatch above has
    // already armed it and returned.
    if(dispatchInput(e)) return;
    // Fall-through arm: reached by a view that manages its own primary press (see
    // managesOwnPrimaryPress — e.g. ClusterView, where Ctrl-pan / Shift-boundary are
    // tried first) when nothing else claimed the Left press.  Same gate, same begin body.
    if(mode == ZOOM || isRubberBandToBeDrawn){
        if(e->button() == Qt::LeftButton)
            beginBaseZoom(e->position().toPoint());
    }
}


void BaseFrame::mouseReleaseEvent(QMouseEvent* e){
    //We do not consider the other button events but we consider key press
    if(e->button() & Qt::LeftButton){
        if(mode == ZOOM){
            bool isZoomed = false;
            //if double click, only update isDoubleClick, action has been taken in mouseDoubleClickEvent
            if(isDoubleClick){
                isDoubleClick = false;
                return;
            }

            //Test if a selected rectangle exist, if so draw it and delete it.
            if(mRubberBand) {
                mRubberBand->hide();
            }

            //Calculate the selected point in world coordinates
            QPoint secondClick;
            QRect r(static_cast<QRect>(window));
            QPoint firstClickOffset;
            if (r.left() != 0) {
                firstClickOffset = QPoint(firstClick.x(),firstClick.y() - Yborder);
            } else {
                firstClickOffset = QPoint(firstClick.x() - Xborder,firstClick.y() - Yborder);
            }

            if(r.left() != 0)
                secondClick = QPoint(e->position().toPoint().x(),e->position().toPoint().y() - Yborder);
            else
                secondClick = QPoint(e->position().toPoint().x() - Xborder,e->position().toPoint().y() - Yborder);

            //If the distance between the first and second selected points are > 5:
            //the user wanted to draw a rectangle otherwise he intended to select a single point
            if((abs(secondClick.x() - firstClickOffset.x()) > 5) || (abs(secondClick.y() - firstClickOffset.y()) > 5)){

                if(r.left() != 0) {
                    secondClick = viewportToWorld(e->position().toPoint().x(),e->position().toPoint().y() - Yborder);
                    firstClick = viewportToWorld(firstClick.x(),firstClick.y() - Yborder);
                } else {
                    secondClick = viewportToWorld(e->position().toPoint().x() - Xborder,e->position().toPoint().y() - Yborder);
                    firstClick = viewportToWorld(firstClick.x() - Xborder,firstClick.y() - Yborder);
                }


                //CAUTION this correction is intended to compensate for a selection in the left margin which is not part of the widget'window.
                //If the widget contains a left margin and draws in the negative abscisses this correction will not work.
                if(firstClick.x() < 0 && Xborder > 0)
                    firstClick.setX(0);
                if(secondClick.x() < 0 && Xborder > 0)
                    secondClick.setX(0);
                isZoomed = window.zoom(firstClick, secondClick);
            } else {
                float factor;

                //Shrink asked
                if(e->modifiers() & Qt::ShiftModifier)
                    factor = static_cast<float>(0.5);
                //Enlarge asked
                else
                    factor = static_cast<float>(2);

                if(r.left() != 0) {
                    secondClick = viewportToWorld(e->position().toPoint().x(),e->position().toPoint().y() - Yborder);
                } else {
                    secondClick = viewportToWorld(e->position().toPoint().x() - Xborder,e->position().toPoint().y() - Yborder);
                }

                //modify the window rectangle
                isZoomed = window.zoom(factor, secondClick);
            }
            if(isZoomed){
                drawContentsMode = REDRAW;
                update();
            }
        }
    }
}

void BaseFrame::mouseMoveEvent(QMouseEvent* e){
    //We do not consider the other button events
    if(e->buttons() == Qt::LeftButton){
        //Test if a selected rectangle exist, if so draw to erase the previous one,
        //update it and draw again.
        if(mRubberBand) {
            mRubberBand->setGeometry(QRect(firstClick, e->position().toPoint()).normalized());
        }
    }
}

void BaseFrame::mouseDoubleClickEvent(QMouseEvent* e){
    if(dispatchInput(e)) return;
    // Double-click resets the view to its full extent.  Gated on the normal-cursor default
    // (NONE) now that the rubber-band ZOOM tool is retired — this is the one behaviour kept
    // from the old ZOOM tool (Overview redesign step 3).
    if(mode == NONE){
        if ((e->button() == Qt::LeftButton) && !(e->modifiers() & Qt::ShiftModifier)){
            //Reset to the initial window
            window.reset();
            drawContentsMode = REDRAW;
            update();
            //Update the boolean so in mouserelease we know that we do not have to zoom
            isDoubleClick = true;
        }
    }
}

void BaseFrame::resizeEvent(QResizeEvent* /*e*/){
    drawContentsMode = REDRAW;
}

/**
* Translates a point (@p vx, @p vy) on the viewport to a QPoint in the world.
* @param vx x coordinate of the point in the viewport's coordinates system (relative to the widget).
* @param vy y coordinate of the point in the viewport's coordinates system (relative to the widget).
*/
QPoint BaseFrame::viewportToWorld(int vx, int vy){

    //Coordinates in the viewport
    float viewportX = vx;
    float viewportY = vy;
    //Coordinates in the window
    float windowX;
    float windowY;
    //Coordinates in the world
    float worldX;
    float worldY;

    //The coordinates of a point take the frame width into account so we have to substract
    //it from the coordinates to have the position inside the viewport (viewport: rectangle inside the frame).
    viewportX -= frameWidth();
    viewportY -= frameWidth();

    //We have to translate the viewport's coordinates to window's coordinates
    //NB: the window is the part of the world which is drawn in the viewport.
    //The transformation is done by using the following formula:
    //windowX = viewportX * (windowWidth/viewportWidth)
    //windowY = viewportY * (windowHeight/viewportHeight)

    windowX = viewportX * (static_cast<float>((static_cast<QRect>(window)).width())/static_cast<float>(viewport.width()));
    windowY = viewportY * (static_cast<float>((static_cast<QRect>(window)).height())/static_cast<float>(viewport.height()));

    //The final step is to translate the window's coordinates to world's coordinates
    //For that, we need the world's coordinates of the window center of coordinates (WindowCoordinatesCenter):
    //WindowCoordinatesCenterX = ((QRect)window).left()
    //WindowCoordinatesCenterY = ((QRect)window).top()
    //The transformation is done by using the following formula:
    //worldX = WindowCoordinatesCenterX + windowX
    //worldY = WindowCoordinatesCenterY + windowY
    worldX = (static_cast<QRect>(window)).left() + windowX;
    worldY = (static_cast<QRect>(window)).top() + windowY;

    return QPoint(static_cast<int>(worldX),static_cast<int>(worldY));
}


/**
* Translates a point (@p wx, @p wy) in the world to a QPoint on the viewport (relative to the widget).
* @param wx x coordinate of the point in the world's coordinates system.
* @param wy y coordinate of the point in the world's coordinates system.
*/
QPoint BaseFrame::worldToViewport(int wx, int wy){

    //Coordinates in the viewport
    float viewportX;
    float viewportY;
    //Coordinates in the window
    float windowX;
    float windowY;
    //Coordinates in the world
    float worldX = wx;
    float worldY = wy;

    //We have to translate the world's coordinates to window's coordinates
    //For that, we need the world's coordinates of the window center of coordinates (WindowCoordinatesCenter):
    //WindowCoordinatesCenterX = ((QRect)window).left()
    //WindowCoordinatesCenterY = ((QRect)window).top()
    //The transformation is done by using the following formula:
    //windowX = worldX - WindowCoordinatesCenterX
    //windowY = worldY - WindowCoordinatesCenterY
    windowX = worldX - (static_cast<QRect>(window)).left();
    windowY = worldY - (static_cast<QRect>(window)).top();

    //We have now to translate the window's coordinates to viewport's coordinates
    //NB: the window is the part of the world which is drawn in the viewport.
    //The transformation is done by using the following formula:
    //viewportX = windowX * (viewportWidth/windowWidth)
    //viewportY = windowY * (viewportHeight/windowHeight)
    viewportX = windowX * (static_cast<float>(viewport.width())/static_cast<float>((static_cast<QRect>(window)).width()));
    viewportY = windowY * (static_cast<float>(viewport.height())/static_cast<float>((static_cast<QRect>(window)).height()));


    //The coordinates of a point take the frame width into account so we have to substract
    //it from the coordinates to have the position inside the viewport (viewport: rectangle inside the frame).
    viewportX += frameWidth();
    viewportY += frameWidth();

    return QPoint(static_cast<int>(viewportX),static_cast<int>(viewportY));
}


long BaseFrame::worldToViewportAbscissa(long wx){
    //Coordinate in the viewport
    float viewportX;
    //Coordinate in the window
    float windowX;
    //Coordinate in the world
    float worldX = wx;

    //We have to translate the world's coordinate to window's coordinate
    //For that, we need the world's coordinates of the window center of coordinates (WindowCoordinatesCenter):
    //WindowCoordinatesCenterX = ((QRect)window).left()
    //The transformation is done by using the following formula:
    //windowX = worldX - WindowCoordinatesCenterX
    windowX = worldX - (static_cast<QRect>(window)).left();

    //We have now to translate the window's coordinate to viewport's coordinate
    //NB: the window is the part of the world which is drawn in the viewport.
    //The transformation is done by using the following formula:
    //viewportX = windowX * (viewportWidth/windowWidth)
    viewportX = windowX * (static_cast<float>(viewport.width())/static_cast<float>((static_cast<QRect>(window)).width()));

    //The coordinates of a point take the frame width into account so we have to substract
    //it from the coordinates to have the position inside the viewport (viewport: rectangle inside the frame).
    viewportX += frameWidth();

    return static_cast<long>(viewportX);

}

long BaseFrame::worldToViewportOrdinate(long wy){
    //Coordinate in the viewport
    float viewportY;
    //Coordinate in the window
    float windowY;
    //Coordinate in the world
    float worldY = wy;

    //We have to translate the world's coordinate to window's coordinate
    //For that, we need the world's coordinates of the window center of coordinates (WindowCoordinatesCenter):
    //WindowCoordinatesCenterY = ((QRect)window).top()
    //The transformation is done by using the following formula:
    //windowY = worldY - WindowCoordinatesCenterY
    windowY = worldY - (static_cast<QRect>(window)).top();

    //We have now to translate the window's coordinate to viewport's coordinate
    //NB: the window is the part of the world which is drawn in the viewport.
    //The transformation is done by using the following formula:
    //viewportY = windowY * (viewportHeight/windowHeight)
    viewportY = windowY * (static_cast<float>(viewport.height())/static_cast<float>((static_cast<QRect>(window)).height()));


    //The coordinates of a point take the frame width into account so we have to substract
    //it from the coordinates to have the position inside the viewport (viewport: rectangle inside the frame).
    viewportY += frameWidth();

    return static_cast<long>(viewportY);
}


